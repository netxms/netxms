#!/bin/bash
#
# Defect injection test for "nxdbmgr check".
#
# usage: run.sh [-d sqlite|pgsql|tsdb] [-H host] [-U user] [-b /path/to/nxdbmgr] [-k]
#
# -k keeps the work directory (logs, configuration, SQLite database) after a successful run.
#
# sqlite (default) uses a fresh database file in a scratch directory. pgsql and tsdb create a
# database named nxdbmgr_check_<random> on the given server with createdb (password from
# PGPASSWORD), and drop only that database on exit. The harness never reads an existing
# nxdbmgr configuration file.
#
# Steps:
#   1. init scratch database
#   2. baseline.sql, forced check (creates per-object data tables), then a check that must be clean
#   3. inject-defects.sql, check with -E must stop at first error found with exit code 1, change
#      nothing and leave database unlocked (assert-after-stop.sql)
#   4. forced check; log must contain every line of expected-first-run.txt and none of
#      unexpected-first-run.txt; assert-after-first-run.sql must pass
#   5. cleanup-report-only.sql, check must be clean; assert-after-cleanup.sql must pass
#   6. inject-bulk-answer.sql, check with answers fed on stdin: "All" to the first link prompt must
#      not answer the delete prompt of the same stage; assert-after-bulk-answer.sql must pass
#
# A check exits with 0 only when the database has no unfixed errors left. Every batch or check that
# prints "SQL query failed" fails the run.
#
# Assertion files are ordinary SQL batches: a false condition inserts a duplicate key into
# nxdbmgr_check_assert, which fails the statement (see baseline.sql).

set -u

DRIVER=sqlite
DBHOST=127.0.0.1
DBUSER=netxms
NXDBMGR=nxdbmgr
KEEP=0

while getopts "d:H:U:b:kh" opt; do
   case "$opt" in
      d) DRIVER="$OPTARG" ;;
      H) DBHOST="$OPTARG" ;;
      U) DBUSER="$OPTARG" ;;
      b) NXDBMGR="$OPTARG" ;;
      k) KEEP=1 ;;
      *) sed -n '2,27p' "$0"; exit 2 ;;
   esac
done

case "$DRIVER" in
   sqlite|pgsql|tsdb) ;;
   *) echo "Unsupported driver: $DRIVER" >&2; exit 2 ;;
esac

FIXTURES=$(cd "$(dirname "$0")" && pwd)
WORK=$(mktemp -d "${TMPDIR:-/tmp}/nxdbmgr-check.XXXXXX")
CONF="$WORK/nxdbmgr.conf"
CREATED_DB=""
STATUS=1

cleanup()
{
   if [ -n "$CREATED_DB" ]; then
      dropdb -h "$DBHOST" -U "$DBUSER" --if-exists "$CREATED_DB" || echo "WARNING: cannot drop database $CREATED_DB" >&2
   fi
   if [ "$STATUS" -eq 0 ] && [ "$KEEP" -eq 0 ]; then
      rm -rf "$WORK"
   else
      echo "Work directory kept: $WORK" >&2
   fi
}
trap cleanup EXIT

fail()
{
   echo "FAIL: $*" >&2
   exit 1
}

case "$DRIVER" in
   sqlite)
      printf 'DBDriver = sqlite\nDBName = %s/check.db\n' "$WORK" > "$CONF"
      ;;
   pgsql|tsdb)
      DBNAME="nxdbmgr_check_$(od -An -N4 -tx1 /dev/urandom | tr -d ' \n')"
      createdb -h "$DBHOST" -U "$DBUSER" "$DBNAME" || fail "cannot create database $DBNAME"
      CREATED_DB="$DBNAME"
      {
         printf 'DBDriver = pgsql\nDBServer = %s\nDBLogin = %s\nDBName = %s\n' "$DBHOST" "$DBUSER" "$DBNAME"
         [ -n "${PGPASSWORD:-}" ] && printf 'DBPassword = %s\n' "$PGPASSWORD"
      } > "$CONF"
      ;;
esac

# run_batch <sql file> <log name>
run_batch()
{
   [ -r "$1" ] || fail "cannot read batch file $1"
   "$NXDBMGR" -c "$CONF" -q batch "$1" > "$WORK/$2.log" 2>&1
   local rc=$?
   if grep -q 'SQL query failed\|Cannot load SQL command file' "$WORK/$2.log"; then
      cat "$WORK/$2.log" >&2
      fail "batch $1 failed"
   fi
   [ $rc -eq 0 ] || fail "batch $1 exited with $rc"
}

# run_check <log name> <expected exit code> [nxdbmgr options...]
# Every check must run to completion; an aborted check is a harness failure even when the defect
# it hit would have been reported later.
run_check()
{
   local name="$1"
   local expected="$2"
   shift 2
   "$NXDBMGR" -c "$CONF" -q "$@" check > "$WORK/$name.log" 2>&1
   local rc=$?
   [ $rc -eq $expected ] || fail "check '$name' exited with $rc, expected $expected (see $WORK/$name.log)"
   grep -q "Database check aborted" "$WORK/$name.log" && fail "check '$name' was aborted (see $WORK/$name.log)"
   grep -q "Database check completed" "$WORK/$name.log" || fail "check '$name' did not complete (see $WORK/$name.log)"
   if grep -q "SQL query failed" "$WORK/$name.log"; then
      fail "check '$name' had a failed SQL query (see $WORK/$name.log)"
   fi
}

# run_interactive_check <log name> <expected exit code> <answer>...
# Runs a check without forced confirmation and feeds one answer line per prompt. A prompt that
# finds no answer left reads end of file, which nxdbmgr treats as "Skip", and the final commit
# prompt then rolls back, so a prompt sequence that differs from the expected one fails the
# state assertions instead of hanging.
run_interactive_check()
{
   local name="$1"
   local expected="$2"
   shift 2
   printf '%s\n' "$@" | "$NXDBMGR" -c "$CONF" -q check > "$WORK/$name.log" 2>&1
   local rc=$?
   [ $rc -eq $expected ] || fail "check '$name' exited with $rc, expected $expected (see $WORK/$name.log)"
   grep -q "Database check aborted" "$WORK/$name.log" && fail "check '$name' was aborted (see $WORK/$name.log)"
   grep -q "Database check completed" "$WORK/$name.log" || fail "check '$name' did not complete (see $WORK/$name.log)"
   if grep -q "SQL query failed" "$WORK/$name.log"; then
      fail "check '$name' had a failed SQL query (see $WORK/$name.log)"
   fi
}

# assert_clean <log name>
assert_clean()
{
   grep -q "Database doesn't contain any errors" "$WORK/$1.log" || fail "check '$1' is not clean (see $WORK/$1.log)"
}

# assert_fragments <log name> <fragment file> present|absent
assert_fragments()
{
   [ -r "$2" ] || fail "cannot read fragment file $2"
   [ -r "$WORK/$1.log" ] || fail "cannot read log $WORK/$1.log"
   local failed=0
   while IFS= read -r line || [ -n "$line" ]; do
      case "$line" in
         ''|'#'*) continue ;;
      esac
      if grep -qF -- "$line" "$WORK/$1.log"; then
         [ "$3" = absent ] && { echo "unexpected in $1.log: $line" >&2; failed=1; }
      else
         [ "$3" = present ] && { echo "missing in $1.log: $line" >&2; failed=1; }
      fi
   done < "$2"
   [ $failed -eq 0 ] || fail "fragment check against $2"
}

echo "Driver: $DRIVER, work directory: $WORK"

echo "Step 1: init"
"$NXDBMGR" -c "$CONF" -q init "$DRIVER" > "$WORK/init.log" 2>&1 || { cat "$WORK/init.log" >&2; fail "init"; }

echo "Step 2: baseline"
run_batch "$FIXTURES/baseline.sql" baseline
run_check baseline-forced 0 -f
run_check baseline-clean 0 -E
assert_clean baseline-clean

echo "Step 3: inject defects, stop at first error"
run_batch "$FIXTURES/inject-defects.sql" inject
"$NXDBMGR" -c "$CONF" -q -E check > "$WORK/stop.log" 2>&1
rc=$?
[ $rc -eq 1 ] || fail "check 'stop' exited with $rc, expected 1 (see $WORK/stop.log)"
grep -q "Check stopped at first error found" "$WORK/stop.log" || fail "check 'stop' did not stop at first error (see $WORK/stop.log)"
grep -q "Database check aborted" "$WORK/stop.log" || fail "check 'stop' did not report abort (see $WORK/stop.log)"
grep -q "SQL query failed" "$WORK/stop.log" && fail "check 'stop' had a failed SQL query (see $WORK/stop.log)"
[ "$(grep -c '(Yes/No.*) N$' "$WORK/stop.log")" -eq 1 ] || fail "check 'stop' did not stop at first prompt (see $WORK/stop.log)"
run_batch "$FIXTURES/assert-after-stop.sql" assert-stop

echo "Step 4: forced repair"
run_check first 1 -f
assert_fragments first "$FIXTURES/expected-first-run.txt" present
assert_fragments first "$FIXTURES/unexpected-first-run.txt" absent
run_batch "$FIXTURES/assert-after-first-run.sql" assert-first

echo "Step 5: cleanup report-only defects"
run_batch "$FIXTURES/cleanup-report-only.sql" cleanup
run_check final 0 -E
assert_clean final
run_batch "$FIXTURES/assert-after-cleanup.sql" assert-final

echo "Step 6: bulk answer scope"
run_batch "$FIXTURES/inject-bulk-answer.sql" inject-bulk
# Prompts: link node 990002 (All), delete node 999990 (No), commit (Yes); node 999990 is left unfixed
run_interactive_check bulk 1 All No Yes
grep -qF 'Unlinked node object "bulk-cannot-relink" [999990]. Delete it?' "$WORK/bulk.log" || fail "delete prompt for node 999990 not shown (see $WORK/bulk.log)"
grep -qF 'Unlinked node object "bulk-cannot-relink" [999990]. Delete it? (Yes/No/All/Skip) Y' "$WORK/bulk.log" && fail "delete prompt for node 999990 answered by bulk answer to link prompt (see $WORK/bulk.log)"
run_batch "$FIXTURES/assert-after-bulk-answer.sql" assert-bulk

echo "PASS"
STATUS=0
