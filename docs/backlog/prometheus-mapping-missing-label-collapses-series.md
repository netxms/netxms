---
worth: later
where: src/agent/subagents/prometheus/handler.cpp
added: 2026-12-07
---
# Prometheus mapping silently collapses series when a name-argument label is missing

`BuildMetricName` substitutes an empty string for a mapped label the sample does not carry. With
`Metric=sys_cpu:Test.CPU.Usage:instance,cpu` and samples that have no `cpu` label, every series of
`sys_cpu` is pushed as `Test.CPU.Usage(172.40.26.21:8180,)`: the series that differ only in some unmapped
label all go to one DCI, overwrite each other, and the last value wins. The README documents the empty
string, but nothing tells the user that it happened.

The receiver logs only the built name ("Pushed metric: ...") and never the sample's label set, so the
user cannot see which labels exist without going to the sender or scraping the source. Possible fixes: log
the full label set of a mapped sample at a high debug level, and/or a debug line naming the missing label
when a name argument resolves to empty.

In the user case that surfaced this (December 2026), the sender labels `cputime` with `cmd` and `pid`, not
`process`, so the mapped label was misnamed. Even with `cmd`, several processes have the same `cmd` and
differ only by `pid`, so they still collapse into one name. Both mistakes go unseen without the label set
in the log. The value of the fix is still unknown: it depends on how often other users meet this. A debug
line may be enough, or the mapping may need a stronger signal (for example, a warning when two series in
one request build the same name).
