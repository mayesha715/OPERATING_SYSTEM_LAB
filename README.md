# CPU Scheduling Algorithms

## Assignment
Operating Systems Lab 2: CPU Scheduling Algorithms to Find Turnaround Time and Waiting Time.

All five algorithms are implemented from scratch in C, with no scheduling libraries:
First-Come First-Served (FCFS), Shortest Job First (SJF) with aging, Shortest Remaining
Time Next (SRTN, event-driven), Round Robin (RR) with context-switch cost, and Lottery
scheduling.

## Files
- `scheduler.c`: the complete program (all five algorithms, the menu, input and output).
- `tests/`: hand-made input files, one or more for each lab task.
- `input.txt`: a sample randomly generated input (50 processes).
- `OS_Lab_Scheduling.docx.pdf`: the lab sheet.

## Compilation

```bash
gcc scheduler.c -o scheduler -lm
```

## Running

```bash
./scheduler                          # asks for n, then writes a NEW random input.txt
./scheduler input.txt                # reuses the existing input.txt
./scheduler tests/challenge.txt      # uses a test file
```

A menu selects the task. Pressing Enter at a prompt accepts the default shown in
brackets; the defaults are the values the lab sheet asks for. Every task run is saved
in a new folder `runs/run_NNN/` with a copy of the input (`input.txt`) and everything
printed (`output.txt`).

| Menu | Task | Recommended input |
|---|---|---|
| 1 | FCFS with idle time and the convoy effect | `tests/task1_fcfs_idle.txt` |
| 2 | SJF starvation and aging (alpha) | `tests/task2_starvation.txt` |
| 3 | Event-driven SRTN vs SJF, preemption count | `tests/task3_large.txt` |
| 4 | Round Robin quantum sweep (q = 1, 2, 4, 8, 16; c = 0 and 1) | `tests/task4_rr.txt` |
| 5 | Lottery log, 1,000-seed statistics, convergence, compensation tickets | `tests/lottery_example.txt` |
| 6 | Integrated program: one algorithm, or all five plus a comparison table | `tests/challenge.txt` |
| 7 | Show the input file | |
| 8 | Generate a new random `input.txt` | |

The lab sheet's worked examples are in `tests/fcfs_example.txt`, `sjf_example.txt`,
`srtn_example.txt`, `srtn_tie.txt`, `rr_example.txt` and `lottery_example.txt`.
`tests/q4_rr_beats_sjf.txt` is a workload where Round Robin beats SJF on response time.

## Input Format

```
# lines starting with # are comments
6                 <- number of processes n
P1  4  7  10      <- PID  Arrival(ms)  Burst(ms)  Tickets
P2  0  3   5
```

PID and tickets are optional, so plain `arrival burst` lines also work. Arrival times
may be in any order and may leave the CPU idle. Each algorithm reads only the fields it
needs.

## Output
For every algorithm the program prints:
- a text Gantt chart, e.g. `| P2 0-3 | IDLE 3-4 | P1 4-11 |` (context switches show as `CS`);
- a table of arrival, burst, completion, turnaround, waiting and response time per process;
- average TAT, WT and RT, CPU utilisation, throughput and the number of context switches.

Formulas: TAT = completion - arrival, WT = TAT - burst, RT = first CPU time - arrival,
utilisation = busy time / total time, throughput = processes / total time.

## Algorithms
All algorithms share one simulation loop over a clock `t`: choose a process, run it,
move the clock, record the Gantt piece. Only the choosing rule differs. Ties always go
to the earlier arrival, then the lower process ID.

| Algorithm | Function | Rule |
|---|---|---|
| FCFS | `run_fcfs()` | Arrival order; each process runs to completion. |
| SJF | `run_sjf()` | Smallest burst among arrived processes; non-preemptive. With aging, effective burst = burst - floor(wait / alpha). |
| SRTN | `run_srtn()` | Least remaining time; preempts only when a new arrival is strictly shorter. Jumps from event to event, so bursts of 1,000,000 ms finish instantly. |
| Round Robin | `run_rr()` | FIFO circular queue, at most q ms per turn; new arrivals join before the preempted process; optional context-switch cost c. |
| Lottery | `run_lottery()` | Random ticket from 1 to the pool, tickets numbered in PID order; the winner runs one quantum. Uses its own seeded generator (SplitMix64 + xorshift64*), so the same seed gives the same run on every computer. |

## Results on the Challenge Set (Task 6)
Round Robin with c = 0; Lottery is the mean over seeds 1 to 100.

| Algorithm | Avg TAT (ms) | Avg WT (ms) | Avg RT (ms) |
|---|---|---|---|
| FCFS | 11.17 | 6.33 | 6.33 |
| SJF | 9.00 | 4.17 | 4.17 |
| SRTN | **8.83** | **4.00** | 3.33 |
| Round Robin q=2 | 11.83 | 7.00 | **2.17** |
| Round Robin q=4 | 11.00 | 6.17 | 4.50 |
| Lottery q=2 | 10.83 | 6.00 | 2.83 |

SRTN gives the lowest turnaround and waiting time; Round Robin with q = 2 gives the
fastest response. The results match every worked example in the lab sheet.
