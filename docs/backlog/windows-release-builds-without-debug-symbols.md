---
worth: yes
where: config.mingw
added: 2026-12-09
---
# Windows release builds ship without debug symbols

Release builds made with `config.mingw` compile without `-g` and link with `-s`, so neither PDB nor
DWARF exists for any shipped Windows binary. A process dump of a hung or crashed customer netxmsd or
nxagentd can only be walked with export symbols: static functions (`Syncer`, `SaveObjects`, client
session handlers) get nearest-export names with large offsets. Found while analyzing a 7.0.5.3 netxmsd
hang (syncer blocked on an object lock); stale MSVC-era PDBs in the install directory made WinDbg
print plausible but wrong stacks.

llvm-mingw can emit CodeView: compile with `-g -gcodeview`, link with `-Wl,--pdb=<name>.pdb` instead
of `-s`. The PDBs then have to be kept per build (Jenkins artifacts or a symbol store) so a dump can be
matched to its exact build.
