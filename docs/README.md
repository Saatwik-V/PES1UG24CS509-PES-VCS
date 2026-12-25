# minigit documentation

Read in this order the first time. Each file stands alone afterwards.

| # | Document | Read it to... | Time |
|---|---|---|---|
| 00 | [Gap analysis](00-gap-analysis.md) | see what was wrong with the original project (20 findings, each with evidence and the commit that fixed it) | 10 min |
| 01 | [Overview and architecture](01-overview-and-architecture.md) | learn how Git works inside and how minigit implements it: objects, the index, refs, checkout, **how diff works**, **how merge works**, gc, fsck, SHA-256, differences from Git | 40 min |
| 02 | [What changed](02-what-changed.md) | see every change, why it was made, the files involved and the commit hash | 10 min |
| 03 | [Build, run, test](03-build-run-test.md) | run the project step by step (Ubuntu and macOS Apple Silicon) | 10 min |
| 04 | [Design decisions](04-design-decisions.md) | understand the trade-offs and what the limits are | 15 min |
| 05 | [Interview guide](05-interview-guide.md) | explain it out loud: pitches, 30 Q&A, glossary, what to claim and not claim | 20 min |

Supporting material:

* [`results/`](results/): raw output of the commands whose numbers appear in the README and docs.
  * `test-run.txt`: `make test` (gcc, clang), `make test-asan`, secret scan. Produced by `scripts/record-test-run.sh`.
  * `demo.txt`: the scripted tour (`make demo`).
  * `mutation-check.txt`: 16 injected bugs, all caught (`scripts/mutation-check.py`).
  * `bench.txt`: timings (`scripts/bench.sh`).
  * `original-stack-overflow.txt`: the original code crashing under `clang -O2` with an 8 MB stack.
* [`assets/`](assets/): the banner and flow diagrams used by the README.
* [`course-report/`](course-report/): the original PES University lab submission (report, screenshots, original README), kept as submitted.

## Suggested path if you have one evening

1. `make && make test && make demo`, and read `results/demo.txt` next to the output (30 min).
2. Read 01 sections 1-2 and 5-6 (checkout), then 7-8 (diff and merge) (60 min).
3. Skim 05, answer the questions out loud without looking (30 min).
4. Open `src/switch.c` (`workdir_switch`), `src/merge.c` (`merge3_text`), `src/diff.c` (`myers_reverse`) and `src/reach.c` next to the matching sections of 01 (60 min).
