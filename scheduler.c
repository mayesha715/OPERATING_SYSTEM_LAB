/*
 * ============================================================================
 *  OS Lab - CPU Scheduling Algorithms
 *  FCFS, SJF (+ aging), SRTN (event-driven), Round Robin (+ context-switch
 *  cost) and Lottery scheduling, with Gantt charts and per-process metrics.
 *
 *  Build : gcc scheduler.c -o scheduler -lm
 *  Run   : ./scheduler                     asks for the number of processes,
 *                                          then generates a new random input.txt
 *          ./scheduler tests/challenge.txt uses an existing input file instead
 *          ./scheduler input.txt           re-uses the last generated file
 *
 *  Every task you run creates a NEW folder runs/run_NNN/ holding
 *      input.txt   the task information used in that run
 *      output.txt  everything printed on the screen (and the values typed in)
 *
 *  Random numbers come from a small seeded generator (SplitMix64 + xorshift64*)
 *  instead of rand(), so the same seed gives the same result on every computer.
 *
 *  Input file format (lines starting with '#' are comments):
 *      n                                 number of processes
 *      [PID]  Arrival  Burst  [Tickets]  one line per process, e.g.  P1 4 7 10
 *                                        PID and Tickets are optional, so the
 *                                        lab sheet's "arrival burst" form works
 *                                        (PID = line order, tickets = 1)
 *
 *  Additional requirements from the course teacher:
 *      1. the user enters the number of processes; the per-process values
 *         are generated at random into input.txt
 *      2. all per-process information (arrival, burst, tickets) is in input.txt
 *      3. a menu is used to select the task
 *      4. each algorithm reads only the fields it needs from the file
 *      5. the time quantum for Round Robin is entered by the user
 *      6. after exit, the next run generates a new input.txt
 *
 *  Tie-breaking everywhere: earlier arrival time first, then lower process ID.
 *
 *  Short words used in the comments:
 *      AT  = arrival time         BT  = burst time (CPU time a process needs)
 *      CT  = completion time      TAT = turnaround time = CT - AT
 *      WT  = waiting time = TAT - BT
 *      RT  = response time = time it first gets the CPU - AT
 *      t   = the simulated clock, in milliseconds (ms)
 *      Gantt chart = the timeline showing which process used the CPU when
 *      index = position of a process in the array (0, 1, 2 ...), while the
 *              PID is its name number (P1 -> 1)
 * ============================================================================
 */

/* printf, scanf, fopen, fgets ... (reading and writing text) */
#include <stdio.h>
/* strtol (text -> number) and exit (stop the program) */
#include <stdlib.h>
/* strcpy, strlen, strtok, strchr (working with text) */
#include <string.h>
/* va_list: lets out() take any number of arguments, like printf */
#include <stdarg.h>
/* errno and EEXIST: tell us why creating a folder failed */
#include <errno.h>
/* sqrt (square root) and fabs (absolute value of a double) */
#include <math.h>
/* time, clock, localtime, strftime (seeds, timing, date of a run) */
#include <time.h>
/* Windows and Linux create folders with different functions: */
#ifdef _WIN32
/* on Windows, _mkdir comes from direct.h */
#include <direct.h>
/* MAKE_DIR(path) creates a folder on Windows */
#define MAKE_DIR(path) _mkdir(path)
#else
/* on Linux / macOS, mkdir comes from sys/stat.h */
#include <sys/stat.h>
/* MAKE_DIR(path) creates a folder (0755 = owner may write, all may read) */
#define MAKE_DIR(path) mkdir((path), 0755)
#endif

/* most processes one input file may contain */
#define MAXN         100
/* most Gantt chart pieces stored for one schedule (more are dropped) */
#define MAXSEG       10000
/* name of the generated input file */
#define DEFAULT_FILE "input.txt"
/* largest arrival time accepted from a file (ms) */
#define MAX_ARRIVAL  1000000000
/* largest burst time accepted from a file (ms) */
#define MAX_BURST    10000000
/* largest q, c or alpha the user may type */
#define MAX_PARAM    1000000

/* In the Gantt chart a positive number is a process ID. These two special
   numbers mark the times when no process is running: */
/* the CPU is idle (nobody is ready) */
#define SEG_IDLE  0
/* the CPU is doing a context switch (Round Robin cost c) */
#define SEG_CS   -1

/* Every time value (ms) is a long long, printed with %lld: a large
   context-switch cost or long bursts can push the clock past the int limit
   (about 2.1 billion), and an int would overflow. */
typedef long long Time;

/* One process: its input values and the results we compute for it */
typedef struct {
    /* process number: P1 -> 1 */
    int  pid;
    /* arrival time and burst time (from the input file) */
    Time arrival, burst;
    /* lottery tickets (from the input file, used only by Lottery) */
    int  tickets;
    /* burst time still left to run (counts down while it runs) */
    Time remaining;
    /* 1 once the process has had the CPU at least once */
    int  started;
    /* the time it first got the CPU (used for the response time) */
    Time start;
    /* completion time, and the three results computed from it */
    Time completion, tat, wt, rt;
} Proc;

/* One piece of the Gantt chart: "pid ran from start to end" */
typedef struct { int pid; Time start, end; } Seg;

/* Everything one run of one algorithm produces */
typedef struct {
    /* algorithm name shown in the output, e.g. "Round Robin (q=4, c=0)" */
    char   name[64];
    /* number of processes */
    int    n;
    /* copies of the processes, with their results filled in */
    Proc   p[MAXN];
    /* the Gantt chart pieces, in time order */
    Seg    seg[MAXSEG];
    /* how many pieces are stored; truncated = 1 if some had to be dropped */
    int    nseg, truncated;
    /* process indexes in the order they first got the CPU, and how many */
    int    order[MAXN], norder;
    /* 1 = print the result table in execution order (FCFS and SJF) */
    int    exec_rows;
    /* index of the process that ran last (-1 = nobody ran yet) */
    int    last;
    /* number of context switches (CPU given to a different process) */
    int    switches;
    /* Round Robin only: ms lost for every context switch */
    int    cs_cost;
    /* SRTN only: how many times a running process was preempted */
    int    preemptions;
    /* SRTN only: how many scheduling events were processed */
    long   events;
    /* CPU time spent on real work, and the time the last process finished */
    Time   busy, makespan;
    /* the three averages, CPU utilisation (%) and throughput (processes/ms) */
    double avg_tat, avg_wt, avg_rt, util, throughput;
} Result;

/* Three results kept as global variables. They are static globals because
   each one is too big (about 250 KB) to be a local variable on the stack. */
static Result R1, R2, R3;
/* the input file the menu is using right now */
static char   g_file[256] = DEFAULT_FILE;
/* output.txt of the current run (NULL when no run is being saved) */
static FILE  *g_out = NULL;

/* quit_program() is written further down, but read_int() uses it first,
   so it is declared here (a "prototype") */
static void quit_program(void);

/* ======================== output: screen + output.txt ==================== */

/* Use out() instead of printf() for results: it prints on the screen and,
   while a run is active, writes the same text to that run's output.txt.
   It is used exactly like printf, e.g.  out("%d ms\n", x);                 */
static void out(const char *fmt, ...)
{
    /* ap walks through the extra arguments that come after fmt */
    va_list ap;
    /* start reading the extra arguments */
    va_start(ap, fmt);
    /* print the text on the screen (like printf) */
    vprintf(fmt, ap);
    /* finished with the arguments for the screen */
    va_end(ap);
    /* if a run is being saved ... */
    if (g_out != NULL) {
        /* ... read the same arguments again from the beginning */
        va_start(ap, fmt);
        /* ... and write the same text into output.txt */
        vfprintf(g_out, fmt, ap);
        /* finished with the arguments for the file */
        va_end(ap);
    }
}

/* ======================== portable random numbers ======================== */
/* rand() gives different numbers on different C libraries (and RAND_MAX may
   be only 32767), so a small generator is used instead: SplitMix64 turns the
   seed into a starting state, xorshift64* produces the numbers. Same seed ->
   same numbers on every computer.                                          */

/* u64 = a 64-bit unsigned whole number (a short name for it) */
typedef unsigned long long u64;
/* the generator's current state: every new number is made from it */
static u64 g_rng;

/* Start the generator from a seed: the same seed always gives the same
   sequence of numbers (SplitMix64 method). */
static void rng_seed(u64 seed)
{
    /* add a big constant, so that small seeds like 0 or 1 also work well */
    u64 z = seed + 0x9E3779B97F4A7C15ULL;
    /* mix the bits: shift, XOR, multiply */
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    /* mix again, so that close seeds give very different states */
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    /* the last mix gives the starting state */
    g_rng = z ^ (z >> 31);
    /* xorshift cannot start from 0 (it would stay 0 forever), so avoid it */
    if (g_rng == 0) g_rng = 0x9E3779B97F4A7C15ULL;
}

/* Next random 64-bit number (xorshift64* method). */
static u64 rng_next(void)
{
    /* take the current state */
    u64 x = g_rng;
    /* scramble it: shift right 12 and XOR */
    x ^= x >> 12;
    /* shift left 25 and XOR */
    x ^= x << 25;
    /* shift right 27 and XOR */
    x ^= x >> 27;
    /* save the new state for the next call */
    g_rng = x;
    /* multiply by a constant to spread the bits well, and return it */
    return x * 0x2545F4914F6CDD1DULL;
}

/* whole number in [lo, hi], every value equally likely (no modulo bias) */
static int rng_range(int lo, int hi)
{
    /* how many values are possible, e.g. lo = 1, hi = 10 -> 10 values */
    u64 span = (u64) ((long long) hi - lo) + 1ULL;
    /* random numbers below this are thrown away, so that every result of
       v % span is equally likely (otherwise small results win slightly) */
    u64 threshold = (0ULL - span) % span, v;
    /* draw numbers ... */
    do {
        /* ... take a new random number */
        v = rng_next();
    /* ... until one is not in the unfair part */
    } while (v < threshold);
    /* turn it into a number from lo to hi */
    return lo + (int) (v % span);
}

/* a new seed for every generated input (short enough to type back in) */
static unsigned long fresh_seed(void)
{
    /* counts the calls, so two seeds made in the same second still differ */
    static u64 counter = 0;
    /* mix the current time (seconds) with the CPU time used so far */
    u64 s = (u64) time(NULL) * 1000003ULL ^ ((u64) clock() << 20);
    /* add a different big number on every call */
    s += 0x9E3779B97F4A7C15ULL * ++counter;
    /* keep at most 9 digits, so it is easy to read and type */
    return (unsigned long) (s % 1000000000ULL);
}

/* ======================== small helpers ================================== */

/* Reads a whole number in [minv, maxv]; rejects things like "5abc".
   Shows the default in brackets: pressing Enter accepts it (def < minv
   means "no default"). The prompt goes to the screen only; the accepted
   value is also written to output.txt so a run records what was typed. */
static int read_int(const char *prompt, int def, int minv, int maxv)
{
    /* buf = the line the user typed; extra = catches junk after the number */
    char buf[128], extra;
    /* the number that was read */
    int x;
    /* keep asking until a valid number is typed */
    for (;;) {
        /* show the question, with the default in brackets if there is one */
        if (def >= minv) printf("%s [%d]: ", prompt, def);
        /* no default: show only the question */
        else             printf("%s: ", prompt);
        /* make sure the question appears before we wait for the answer */
        fflush(stdout);
        /* read one line; end of input (Ctrl+D) ends the program */
        if (fgets(buf, sizeof buf, stdin) == NULL) quit_program();
        /* the line is empty (only Enter was pressed): take the default */
        if (def >= minv && sscanf(buf, " %c", &extra) != 1) x = def;
        /* otherwise it must be exactly one number inside the allowed range */
        else if (sscanf(buf, "%d %c", &x, &extra) != 1 || x < minv || x > maxv) {
            /* tell the user what is allowed */
            printf("  Please enter a whole number from %d to %d.\n", minv, maxv);
            /* and ask again */
            continue;
        }
        /* write the accepted value into output.txt (the run's record) */
        if (g_out != NULL) fprintf(g_out, "%s: %d\n", prompt, x);
        /* give the number back */
        return x;
    }
}

/* waits until the user presses Enter, so the output can be read first */
static void pause_enter(void)
{
    /* room for the line typed (what was typed does not matter) */
    char buf[128];
    /* tell the user what to do */
    printf("\nPress Enter to return to the menu...");
    /* show the message now */
    fflush(stdout);
    /* wait for Enter; end of input ends the program */
    if (fgets(buf, sizeof buf, stdin) == NULL) quit_program();
}

/* Tie-break rule: returns 1 if process a should go before process b
   (earlier arrival first, then lower PID), otherwise 0 */
static int comes_first(const Proc *a, const Proc *b)
{
    /* different arrival times: the one that arrived earlier goes first */
    if (a->arrival != b->arrival) return a->arrival < b->arrival;
    /* same arrival time: the lower process ID goes first */
    return a->pid < b->pid;
}

/* idx[] = process indexes sorted by (arrival, pid) - insertion sort.
   The processes themselves are not moved, only their index numbers. */
static void order_by_arrival(const Proc p[], int n, int idx[])
{
    /* i, j = loop counters; k = the index being put into place */
    int i, j, k;
    /* start with 0, 1, 2, ... (the order of the file) */
    for (i = 0; i < n; i++) idx[i] = i;
    /* insertion sort: take each index from the second one on ... */
    for (i = 1; i < n; i++) {
        /* ... this is the index to put into its correct place */
        k = idx[i];
        /* move one place right every index whose process should come after k */
        for (j = i - 1; j >= 0 && comes_first(&p[k], &p[idx[j]]); j--) idx[j + 1] = idx[j];
        /* put k into the gap that was opened */
        idx[j + 1] = k;
    }
}

/* idx[] = process indexes sorted by pid (same insertion sort) */
static void order_by_pid(const Proc p[], int n, int idx[])
{
    /* i, j = loop counters; k = the index being put into place */
    int i, j, k;
    /* start with 0, 1, 2, ... */
    for (i = 0; i < n; i++) idx[i] = i;
    /* take each index from the second one on ... */
    for (i = 1; i < n; i++) {
        /* ... this is the index to put into place */
        k = idx[i];
        /* move one place right every index with a bigger PID */
        for (j = i - 1; j >= 0 && p[k].pid < p[idx[j]].pid; j--) idx[j + 1] = idx[j];
        /* put k into the gap */
        idx[j + 1] = k;
    }
}

/* sort an array of times from smallest to largest (insertion sort) */
static void sort_times(Time a[], int n)
{
    /* loop counters */
    int i, j;
    /* the value being put into place */
    Time key;
    /* take each value from the second one on ... */
    for (i = 1; i < n; i++) {
        /* ... remember it */
        key = a[i];
        /* move every bigger value one place to the right */
        for (j = i - 1; j >= 0 && a[j] > key; j--) a[j + 1] = a[j];
        /* put the value into the free place */
        a[j + 1] = key;
    }
}

/* Convoy demo input: the SAME arrival instants and the SAME burst times,
   only which burst arrives when is changed (longest first or shortest
   first). PIDs follow the arrival order. */
static void convoy_variant(const Proc in[], int n, Proc v[], int longest_first)
{
    /* copies of all the arrival times and all the burst times */
    Time times[MAXN], bursts[MAXN];
    /* loop counter */
    int k;
    /* copy the arrival and burst times out of the processes */
    for (k = 0; k < n; k++) { times[k] = in[k].arrival; bursts[k] = in[k].burst; }
    /* arrival times from earliest to latest */
    sort_times(times, n);
    /* burst times from shortest to longest */
    sort_times(bursts, n);
    /* build the new processes one by one */
    for (k = 0; k < n; k++) {
        /* PIDs follow the arrival order: P1 arrives first */
        v[k].pid     = k + 1;
        /* the k-th earliest arrival time */
        v[k].arrival = times[k];
        /* longest first: the biggest burst arrives first; else the smallest */
        v[k].burst   = longest_first ? bursts[n - 1 - k] : bursts[k];
        /* tickets are not used by FCFS */
        v[k].tickets = 1;
    }
}

/* ======================== result bookkeeping ============================= */

/* Prepare a Result before an algorithm runs: copy the processes in and
   set every counter back to zero */
static void init_result(Result *r, const char *name, const Proc in[], int n)
{
    /* loop counter */
    int i;
    /* copy the algorithm name (at most 63 characters) */
    strncpy(r->name, name, sizeof r->name - 1);
    /* make sure the name ends with the end-of-text character */
    r->name[sizeof r->name - 1] = '\0';
    /* remember the number of processes */
    r->n = n;
    /* empty Gantt chart, no switches and no preemptions yet */
    r->nseg = r->truncated = r->switches = r->preemptions = 0;
    /* nobody has started, normal table order, no switch cost */
    r->norder = r->exec_rows = r->cs_cost = 0;
    /* no SRTN events yet */
    r->events = 0;
    /* no process has run yet */
    r->last = -1;
    /* for every process ... */
    for (i = 0; i < n; i++) {
        /* ... copy its input values */
        r->p[i] = in[i];
        /* ... its whole burst is still to run */
        r->p[i].remaining = in[i].burst;
        /* ... it has not had the CPU yet */
        r->p[i].started = 0;
        /* ... and has no start or completion time yet */
        r->p[i].start = r->p[i].completion = 0;
    }
}

/* append a Gantt segment; merge = join with the previous one if it is the
   same process and continues it without a gap */
static void add_seg(Result *r, int pid, Time start, Time end, int merge)
{
    /* the last piece stored so far (NULL if the chart is still empty) */
    Seg *last = r->nseg > 0 ? &r->seg[r->nseg - 1] : NULL;
    /* a piece of zero length is not stored */
    if (end <= start) return;
    /* the same process continues right where its last piece ended: */
    if (merge && last != NULL && last->pid == pid && last->end == start) {
        /* just make the last piece longer */
        last->end = end;
        /* nothing more to do */
        return;
    }
    /* the chart is full: remember that pieces had to be dropped */
    if (r->nseg == MAXSEG) { r->truncated = 1; return; }
    /* store the new piece: who ran ... */
    r->seg[r->nseg].pid = pid;
    /* ... from when ... */
    r->seg[r->nseg].start = start;
    /* ... until when */
    r->seg[r->nseg].end = end;
    /* one more piece in the chart */
    r->nseg++;
}

/* first time process idx gets the CPU: remember the time (for RT) and the
   order of first dispatch (execution order) */
static void mark_start(Result *r, int idx, Time t)
{
    /* a short name for the process */
    Proc *p = &r->p[idx];
    /* only the FIRST time it gets the CPU counts */
    if (!p->started) {
        /* it has started now */
        p->started = 1;
        /* remember when (response time = start - arrival) */
        p->start = t;
        /* add it to the end of the execution order list */
        r->order[r->norder++] = idx;
    }
}

/* call each time process idx is given the CPU. Returns 1 (and counts it)
   when this is a context switch: a different process from the one that
   ran last. The very first dispatch is not a switch. */
static int count_switch(Result *r, int idx)
{
    /* a switch = somebody ran before AND it was a different process */
    int sw = r->last != -1 && r->last != idx;
    /* count it */
    if (sw) r->switches++;
    /* idx is now the process that ran last */
    r->last = idx;
    /* tell the caller whether it was a switch */
    return sw;
}

/* earliest arrival time after t among unfinished processes, -1 if none */
static Time next_arrival(const Result *r, Time t)
{
    /* loop counter */
    int i;
    /* the earliest arrival found so far (-1 = none found yet) */
    Time best = -1;
    /* look at every process */
    for (i = 0; i < r->n; i++)
        /* not finished, arrives after t, and earlier than the best so far? */
        if (r->p[i].remaining > 0 && r->p[i].arrival > t &&
            (best == -1 || r->p[i].arrival < best))
            /* then it is the new earliest arrival */
            best = r->p[i].arrival;
    /* the earliest future arrival (-1 if nobody else is coming) */
    return best;
}

/* TAT = CT - AT,  WT = TAT - BT,  RT = first CPU time - AT */
static void finalize(Result *r)
{
    /* loop counter */
    int i;
    /* sums of all TATs, WTs and RTs (for the averages) */
    double st = 0, sw = 0, sr = 0;
    /* start counting busy time and makespan from 0 */
    r->busy = r->makespan = 0;
    /* for every process ... */
    for (i = 0; i < r->n; i++) {
        /* a short name for the process */
        Proc *p = &r->p[i];
        /* turnaround time = completion - arrival */
        p->tat = p->completion - p->arrival;
        /* waiting time = turnaround - burst (the time it was NOT running) */
        p->wt  = p->tat - p->burst;
        /* response time = first time on the CPU - arrival */
        p->rt  = p->start - p->arrival;
        /* add the three values to their sums */
        st += p->tat;  sw += p->wt;  sr += p->rt;
        /* the CPU did useful work for this process's whole burst */
        r->busy += p->burst;
        /* makespan = the latest completion time of all processes */
        if (p->completion > r->makespan) r->makespan = p->completion;
    }
    /* average turnaround time */
    r->avg_tat    = st / r->n;
    /* average waiting time */
    r->avg_wt     = sw / r->n;
    /* average response time */
    r->avg_rt     = sr / r->n;
    /* CPU utilisation = % of the total time the CPU did useful work */
    r->util       = 100.0 * r->busy / r->makespan;
    /* throughput = processes finished per ms */
    r->throughput = (double) r->n / r->makespan;
}

/* ======================== 1. FCFS ======================================== */
/* First Come First Served: processes run in arrival order, each one until
   it is finished (non-preemptive). */

static void run_fcfs(const Proc in[], int n, Result *r)
{
    /* idx = process indexes in arrival order; i = loop counter */
    int idx[MAXN], i;
    /* the clock starts at time 0 */
    Time t = 0;
    /* copy the processes in and reset the counters */
    init_result(r, "FCFS", in, n);
    /* print the result table in execution order */
    r->exec_rows = 1;
    /* sort by arrival time (ties: lower PID first) */
    order_by_arrival(r->p, n, idx);
    /* run the processes one after the other */
    for (i = 0; i < n; i++) {
        /* a short name for the next process in arrival order */
        Proc *p = &r->p[idx[i]];
        /* it has not arrived yet: */
        if (t < p->arrival) {
            /* the CPU is idle until it arrives */
            add_seg(r, SEG_IDLE, t, p->arrival, 1);
            /* move the clock forward to its arrival */
            t = p->arrival;
        }
        /* count a context switch if a different process ran before */
        count_switch(r, idx[i]);
        /* it gets the CPU now (records start time and execution order) */
        mark_start(r, idx[i], t);
        /* in the Gantt chart it runs from t for its whole burst */
        add_seg(r, p->pid, t, t + p->burst, 0);
        /* the clock moves forward by the burst time */
        t += p->burst;
        /* nothing is left to run */
        p->remaining = 0;
        /* it finished at time t */
        p->completion = t;
    }
    /* compute TAT, WT, RT, the averages, utilisation and throughput */
    finalize(r);
}

/* ======================== 2. SJF (+ aging) =============================== */
/* Shortest Job First (non-preemptive): whenever the CPU becomes free, the
   arrived process with the SMALLEST burst runs until it is finished.
   alpha = 0 : plain non-preemptive SJF
   alpha > 0 : aging, effective burst = burst - floor(waiting time / alpha),
               so a process that waits long looks "shorter" and gets picked */

static void run_sjf(const Proc in[], int n, int alpha, Result *r)
{
    /* done = finished processes; best = the chosen process (-1 = none) */
    int done = 0, i, best;
    /* the clock, the key of the best process, the key being checked */
    Time t = 0, best_key, key;
    /* the name shown in the output */
    char name[64];
    /* name with aging ... */
    if (alpha > 0) sprintf(name, "SJF with aging (alpha=%d)", alpha);
    /* ... or without aging */
    else           strcpy(name, "SJF (non-preemptive)");
    /* copy the processes in and reset the counters */
    init_result(r, name, in, n);
    /* print the result table in execution order */
    r->exec_rows = 1;

    /* repeat until every process has finished */
    while (done < n) {
        /* nobody chosen yet */
        best = -1;
        /* any start value (it is replaced by the first candidate) */
        best_key = 0;
        /* look at every process */
        for (i = 0; i < n; i++) {
            /* a short name for the process */
            Proc *p = &r->p[i];
            /* skip finished processes and those that have not arrived yet */
            if (p->remaining == 0 || p->arrival > t) continue;
            /* the key is its burst time ... */
            key = p->burst;
            /* ... made smaller by aging: 1 less for every alpha ms waited */
            if (alpha > 0) key -= (t - p->arrival) / alpha;
            /* smaller key wins; equal key: earlier arrival, then lower PID */
            if (best == -1 || key < best_key ||
                (key == best_key && comes_first(p, &r->p[best]))) {
                /* it is the best one so far */
                best = i;
                /* remember its key */
                best_key = key;
            }
        }
        /* nobody has arrived yet: */
        if (best == -1) {
            /* the next time a process arrives */
            Time na = next_arrival(r, t);
            /* the CPU is idle until then */
            add_seg(r, SEG_IDLE, t, na, 1);
            /* move the clock to that arrival */
            t = na;
            /* and choose again */
            continue;
        }
        /* count a context switch if a different process ran before */
        count_switch(r, best);
        /* the chosen process gets the CPU now */
        mark_start(r, best, t);
        /* it runs its whole burst (non-preemptive) */
        add_seg(r, r->p[best].pid, t, t + r->p[best].burst, 0);
        /* the clock moves forward by its burst */
        t += r->p[best].burst;
        /* nothing is left to run */
        r->p[best].remaining = 0;
        /* it finished at time t */
        r->p[best].completion = t;
        /* one more process finished */
        done++;
    }
    /* compute the times and the averages */
    finalize(r);
}

/* ======================== 3. SRTN (event-driven) ========================= */
/* Shortest Remaining Time Next = preemptive SJF: the arrived process with
   the least REMAINING time runs, and a new arrival can take the CPU away.
   Event-driven: instead of moving 1 ms at a time, the clock jumps straight
   to the next event (next arrival or the current process finishing), so the
   running time does not depend on how large the burst times are.          */

static void run_srtn(const Proc in[], int n, Result *r)
{
    /* done = finished; cur = running process (-1 = none); best = shortest */
    int done = 0, cur = -1, i, best;
    /* the clock, the next arrival time, the end of the current stretch */
    Time t = 0, next, end;
    /* copy the processes in and reset the counters */
    init_result(r, "SRTN (preemptive SJF)", in, n);

    /* repeat until every process has finished */
    while (done < n) {
        /* find the arrived process with the shortest remaining time */
        best = -1;
        /* look at every process */
        for (i = 0; i < n; i++) {
            /* a short name for the process */
            Proc *p = &r->p[i];
            /* skip finished processes and those that have not arrived yet */
            if (p->remaining == 0 || p->arrival > t) continue;
            /* less remaining time wins; equal: earlier arrival, lower PID */
            if (best == -1 || p->remaining < r->p[best].remaining ||
                (p->remaining == r->p[best].remaining && comes_first(p, &r->p[best])))
                /* it is the best one so far */
                best = i;
        }
        /* nobody has arrived yet: */
        if (best == -1) {
            /* the next time a process arrives */
            next = next_arrival(r, t);
            /* the CPU is idle until then */
            add_seg(r, SEG_IDLE, t, next, 1);
            /* move the clock to that arrival */
            t = next;
            /* and choose again */
            continue;
        }
        /* the CPU was free: */
        if (cur == -1) {
            /* the best process starts running */
            cur = best;
        /* a process with STRICTLY less remaining time preempts the running one */
        } else if (r->p[best].remaining < r->p[cur].remaining) {
            /* switch to the shorter process */
            cur = best;
            /* count the preemption */
            r->preemptions++;
        }
        /* (equal remaining time: the running process keeps the CPU) */

        /* one pass of this loop = one scheduling event */
        r->events++;
        /* count a context switch if a different process ran before */
        count_switch(r, cur);
        /* record the start time the first time it runs */
        mark_start(r, cur, t);
        /* if nothing interrupts it, it finishes at t + remaining */
        end  = t + r->p[cur].remaining;
        /* but a new arrival before that is the next event */
        next = next_arrival(r, t);
        /* so it runs only until that arrival (then we decide again) */
        if (next != -1 && next < end) end = next;

        /* add this stretch to the Gantt chart (joined to its previous piece) */
        add_seg(r, r->p[cur].pid, t, end, 1);
        /* it used (end - t) ms of its remaining time */
        r->p[cur].remaining -= end - t;
        /* jump the clock to the event */
        t = end;
        /* it has finished: */
        if (r->p[cur].remaining == 0) {
            /* record its completion time */
            r->p[cur].completion = t;
            /* one more process finished */
            done++;
            /* the CPU is free again */
            cur = -1;
        }
    }
    /* compute the times and the averages */
    finalize(r);
}

/* ======================== 4. Round Robin (+ context switch) ============== */
/* Every process gets at most q ms (the time quantum) at a time. If it is
   not finished, it goes to the back of the ready queue (first in, first out). */

/* The ready queue: a circular array of process indexes.
   head = where the next one is taken out, tail = where a new one goes in,
   count = how many are waiting. */
typedef struct { int a[MAXN + 1]; int head, tail, count; } Queue;

/* put process index x at the back of the queue */

static void q_push(Queue *q, int x)
{
    /* store it at the tail */
    q->a[q->tail] = x;
    /* move the tail one place on (back to 0 after the end: circular) */
    q->tail = (q->tail + 1) % (MAXN + 1);
    /* one more process waiting */
    q->count++;
}

/* take the process index at the front of the queue */
static int q_pop(Queue *q)
{
    /* the index at the head */
    int x = q->a[q->head];
    /* move the head one place on (circular) */
    q->head = (q->head + 1) % (MAXN + 1);
    /* one process fewer waiting */
    q->count--;
    /* give it back */
    return x;
}

/* c = context-switch cost, charged whenever the CPU is given to a process
   different from the one that ran last (also after an idle period, never for
   the very first dispatch).                                                 */
static void run_rr(const Proc in[], int n, int q, int c, Result *r)
{
    /* idx = arrival order; nexti = next process in idx that has not arrived;
       done = finished processes; cur = process taken from the queue */
    int idx[MAXN], nexti = 0, done = 0, cur;
    /* the clock, and how long the current process runs this turn */
    Time t = 0, run;
    /* the name shown in the output */
    char name[64];
    /* the ready queue */
    Queue rq;
    /* start with an empty queue */
    rq.head = rq.tail = rq.count = 0;
    /* e.g. "Round Robin (q=4, c=0)" */
    sprintf(name, "Round Robin (q=%d, c=%d)", q, c);
    /* copy the processes in and reset the counters */
    init_result(r, name, in, n);
    /* remember the switch cost (it is printed in the summary) */
    r->cs_cost = c;
    /* processes join the queue in arrival order */
    order_by_arrival(r->p, n, idx);

    /* repeat until every process has finished */
    while (done < n) {
        /* everybody who has arrived by time t joins the queue */
        while (nexti < n && r->p[idx[nexti]].arrival <= t) q_push(&rq, idx[nexti++]);
        /* the queue is empty: nobody is ready */
        if (rq.count == 0) {
            /* the CPU is idle until the next arrival */
            add_seg(r, SEG_IDLE, t, r->p[idx[nexti]].arrival, 0);
            /* move the clock to that arrival */
            t = r->p[idx[nexti]].arrival;
            /* go back and let it join the queue */
            continue;
        }
        /* take the process at the front of the queue */
        cur = q_pop(&rq);
        /* a different process than last time = a context switch: */
        if (count_switch(r, cur)) {
            /* show the switch (c ms) in the Gantt chart */
            add_seg(r, SEG_CS, t, t + c, 0);
            /* the switch costs c ms */
            t += c;
        }
        /* record the start time the first time it runs */
        mark_start(r, cur, t);
        /* it runs one quantum, or less if it needs less */
        run = r->p[cur].remaining < q ? r->p[cur].remaining : q;
        /* add this time slice to the Gantt chart */
        add_seg(r, r->p[cur].pid, t, t + run, 0);
        /* the clock moves forward */
        t += run;
        /* less work is left */
        r->p[cur].remaining -= run;

        /* processes that arrived meanwhile (or exactly now) join the queue
           BEFORE the preempted process */
        while (nexti < n && r->p[idx[nexti]].arrival <= t) q_push(&rq, idx[nexti++]);
        /* not finished: back to the end of the queue */
        if (r->p[cur].remaining > 0) q_push(&rq, cur);
        /* finished: record its completion time and count it */
        else { r->p[cur].completion = t; done++; }
    }
    /* compute the times and the averages */
    finalize(r);
}

/* ======================== 5. Lottery ===================================== */
/* At every scheduling point one ticket number is drawn at random from all
   the tickets held by ready processes; the holder runs for one quantum q.
   More tickets = bigger chance to win = bigger share of the CPU. */

/* Lottery options. Most runs only need q and seed: see lot_opts(). */
typedef struct {
    /* time quantum */
    int      q;
    /* random seed: the same seed gives the same run */
    unsigned seed;
    /* 1 = print the draw at every scheduling point */
    int      show_log;
    /* bonus: compensation tickets on (1) or off (0) */
    int      compensate;
    /* bonus: process io_idx is I/O-bound and runs only io_use ms each time
       it wins (io_idx = -1: there is no such process) */
    int      io_idx, io_use;
    /* optional counters: quanta won by each process while ALL processes were
       runnable, and the number of such quanta (NULL = not counted) */
    int     *wins, *allq;
    /* optional counters: CPU ms received in that same window */
    Time    *cpu, *allcpu;
} LotOpts;

/* default options: only q and seed are set, everything else is off */
static LotOpts lot_opts(int q, unsigned seed)
{
    /* the options being filled in */
    LotOpts o;
    /* the time quantum */
    o.q = q;
    /* the seed */
    o.seed = seed;
    /* no log, no compensation, no I/O time */
    o.show_log = o.compensate = o.io_use = 0;
    /* no I/O-bound process */
    o.io_idx = -1;
    /* no win counters */
    o.wins = o.allq = NULL;
    /* no CPU-time counters */
    o.cpu = o.allcpu = NULL;
    /* give the options back */
    return o;
}

/* tickets a process holds right now (compensated tickets if it has any) */
#define EFF_TICKETS(i) (comp[i] > 0 ? comp[i] : r->p[i].tickets)

/* prints the ticket numbers of each ready process, e.g.  P1=1-10  P2=11-30 */
static void print_ticket_ranges(const Result *r, const int pidx[], const int comp[], Time t)
{
    /* k = position in PID order; i = process index; lo = next free ticket */
    int k, i, lo = 1;
    /* start of the line */
    out("        tickets:");
    /* go through the processes in PID order */
    for (k = 0; k < r->n; k++) {
        /* the k-th process by PID */
        i = pidx[k];
        /* finished or not arrived yet: it holds no tickets now */
        if (r->p[i].remaining == 0 || r->p[i].arrival > t) continue;
        /* its tickets are numbered lo .. lo + tickets - 1 */
        out("  P%d=%d-%d", r->p[i].pid, lo, lo + EFF_TICKETS(i) - 1);
        /* the next process's numbers start right after these */
        lo += EFF_TICKETS(i);
    }
    /* end of the line */
    out("\n");
}

/* runs the lottery scheduler on the processes; o holds the options
   (quantum, seed, log on/off and the bonus settings) */
static void run_lottery(const Proc in[], int n, const LotOpts *o, Result *r)
{
    /* pidx = process indexes in PID order; shown = tickets shown in the last
       ticket line; comp = compensation tickets (0 = none) */
    int pidx[MAXN], shown[MAXN], comp[MAXN];
    /* done = finished; q = quantum; pool = all tickets in the draw;
       ready = ready processes; changed = 1 if the ticket numbers changed;
       draw = winning ticket; sum = running total; win = winner; eff = tickets */
    int done = 0, q = o->q, i, k, pool, ready, changed, draw, sum, win, eff;
    /* the clock, and how long the winner runs */
    Time t = 0, run;
    /* text for the name and for the parts of one log line */
    char name[80], a[32], b[24], d[24], e[64];
    /* compensation tickets before rounding */
    double ct;

    /* e.g. "Lottery (q=2, seed=1)" */
    sprintf(name, "Lottery (q=%d, seed=%u%s)", q, o->seed, o->compensate ? ", compensation" : "");
    /* copy the processes in and reset the counters */
    init_result(r, name, in, n);
    /* tickets are numbered in PID order */
    order_by_pid(r->p, n, pidx);
    /* nothing shown yet, and no compensation tickets yet */
    for (i = 0; i < n; i++) shown[i] = comp[i] = 0;
    /* start the random generator: same seed -> same draws */
    rng_seed(o->seed);

    /* repeat until every process has finished */
    while (done < n) {
        /* count the tickets of the ready processes */
        pool = ready = changed = 0;
        /* go through the processes in PID order */
        for (k = 0; k < n; k++) {
            /* the k-th process by PID */
            i = pidx[k];
            /* its tickets if it is ready (arrived and not finished), else 0 */
            eff = (r->p[i].remaining > 0 && r->p[i].arrival <= t) ? EFF_TICKETS(i) : 0;
            /* a ready process adds its tickets to the pool */
            if (eff > 0) { pool += eff; ready++; }
            /* its tickets changed: the ticket numbers must be printed again */
            if (eff != shown[i]) changed = 1;
            /* remember what it holds now */
            shown[i] = eff;
        }
        /* nobody is ready: */
        if (pool == 0) {
            /* the next time a process arrives */
            Time na = next_arrival(r, t);
            /* the CPU is idle until then */
            add_seg(r, SEG_IDLE, t, na, 0);
            /* write it in the log */
            if (o->show_log) out("t=%-5lld CPU idle until %lld\n", t, na);
            /* move the clock to that arrival */
            t = na;
            /* and draw again */
            continue;
        }
        /* print the ticket numbers whenever they changed */
        if (o->show_log && changed) print_ticket_ranges(r, pidx, comp, t);

        /* draw the winning ticket: a random number from 1 to pool */
        draw = rng_range(1, pool);
        /* find who holds that ticket: add up the tickets in PID order ... */
        sum = 0;
        /* ... nobody found yet */
        win = -1;
        /* ... until the running total reaches the drawn number */
        for (k = 0; k < n && win == -1; k++) {
            /* the k-th process by PID */
            i = pidx[k];
            /* not ready: it holds no tickets, skip it */
            if (r->p[i].remaining == 0 || r->p[i].arrival > t) continue;
            /* add its tickets */
            sum += EFF_TICKETS(i);
            /* the draw is inside its range: it wins */
            if (draw <= sum) win = i;
        }
        /* bonus: compensation tickets end when the process wins */
        comp[win] = 0;

        /* it runs one quantum, or less if it needs less */
        run = r->p[win].remaining < q ? r->p[win].remaining : q;
        /* bonus: the I/O-bound process gives up the CPU early */
        if (win == o->io_idx && o->io_use < run) run = o->io_use;
        /* statistics: count the win if all processes were in the draw */
        if (ready == n && o->wins != NULL) { o->wins[win]++; (*o->allq)++; }
        /* statistics: count the CPU time it gets in that same window */
        if (ready == n && o->cpu != NULL)  { o->cpu[win] += run; (*o->allcpu) += run; }

        /* count a context switch if a different process ran before */
        count_switch(r, win);
        /* record the start time the first time it runs */
        mark_start(r, win, t);
        /* add this time slice to the Gantt chart */
        add_seg(r, r->p[win].pid, t, t + run, 0);
        /* less work is left */
        r->p[win].remaining -= run;

        /* log line, e.g.  t=0  pool=35  draw=24 -> P2 runs 0-2  (P2 left 4) */
        if (o->show_log) {
            /* the time */
            sprintf(a, "t=%lld", t);
            /* the number of tickets in the draw */
            sprintf(b, "pool=%d", pool);
            /* the ticket drawn */
            sprintf(d, "draw=%d", draw);
            /* who runs, from when to when */
            sprintf(e, "P%d runs %lld-%lld", r->p[win].pid, t, t + run);
            /* print the four parts in fixed-width columns */
            out("%-7s %-9s %-8s-> %-15s ", a, b, d, e);
            /* how much it still needs ... */
            if (r->p[win].remaining > 0) out("(P%d left %lld)\n", r->p[win].pid, r->p[win].remaining);
            /* ... or that it has finished */
            else                         out("(P%d done)\n", r->p[win].pid);
        }
        /* bonus: used only a fraction f = run/q of its quantum -> tickets x 1/f */
        if (o->compensate && run < q && r->p[win].remaining > 0) {
            /* new tickets = tickets x q / run, rounded to the nearest whole */
            ct = (double) r->p[win].tickets * q / run + 0.5;
            /* at most 1,000,000, so the ticket pool cannot overflow */
            comp[win] = ct > 1e6 ? 1000000 : (int) ct;
            /* write the compensation in the log */
            if (o->show_log)
                /* e.g. "P3 used 1 of 2 ms -> tickets 5 x 2/1 = 10 ..." */
                out("        P%d used %lld of %d ms -> tickets %d x %d/%lld = %d until it wins again\n",
                       r->p[win].pid, run, q, r->p[win].tickets, q, run, comp[win]);
        }
        /* the clock moves forward */
        t += run;
        /* finished: record its completion time and count it */
        if (r->p[win].remaining == 0) { r->p[win].completion = t; done++; }
    }
    /* compute the times and the averages */
    finalize(r);
}
/* EFF_TICKETS is only meant for the two functions above */
#undef EFF_TICKETS

/* ======================== printing ======================================= */

/* prints the Gantt chart, e.g.  | P1 0-4 | IDLE 4-6 | P2 6-9 |
   (a new line is started before 100 characters) */
static void print_gantt(const Result *r)
{
    /* item = one box like " P1 0-4 |"; lab = its label (P1, IDLE or CS) */
    char item[64], lab[16];
    /* i = piece number; col = current column on the line; len = box width */
    int i, col = 1, len;
    /* the title and the first bar */
    out("Gantt chart:\n|");
    /* one box for every piece */
    for (i = 0; i < r->nseg; i++) {
        /* an idle piece */
        if      (r->seg[i].pid == SEG_IDLE) strcpy(lab, "IDLE");
        /* a context-switch piece */
        else if (r->seg[i].pid == SEG_CS)   strcpy(lab, "CS");
        /* a process: P followed by its number */
        else                                sprintf(lab, "P%d", r->seg[i].pid);
        /* build the box text, e.g. " P1 0-4 |" */
        sprintf(item, " %s %lld-%lld |", lab, r->seg[i].start, r->seg[i].end);
        /* its width in characters */
        len = (int) strlen(item);
        /* it would pass 100 characters: continue on a new line */
        if (col + len > 100) { out("\n|"); col = 1; }
        /* print the box */
        out("%s", item);
        /* move the column on */
        col += len;
    }
    /* end the chart's last line */
    out("\n");
    /* say so if some pieces could not be stored */
    if (r->truncated) out("(Gantt chart truncated after %d segments)\n", MAXSEG);
}

/* prints one row per process: arrival, burst, (tickets), CT, TAT, WT, RT */
static void print_table(const Result *r, int show_tickets)
{
    /* idx = the row order; width = length of the dashed line */
    int idx[MAXN], i, width = show_tickets ? 81 : 72;
    /* FCFS / SJF: rows in execution order (as the lab sheet shows them) */
    if (r->exec_rows) {
        /* use the order in which the processes first got the CPU */
        for (i = 0; i < r->n; i++) idx[i] = r->order[i];
        /* say so above the table */
        out("\n(rows in execution order)");
    /* every other algorithm: */
    } else {
        /* rows in PID order */
        order_by_pid(r->p, r->n, idx);
    }
    /* the first column headings */
    out("\n%-8s %8s %8s", "Process", "Arrival", "Burst");
    /* a Tickets column only for Lottery */
    if (show_tickets) out(" %8s", "Tickets");
    /* the remaining headings */
    out(" %11s %11s %9s %9s\n", "Completion", "Turnaround", "Waiting", "Response");
    /* a dashed line under the headings */
    for (i = 0; i < width; i++) out("-");
    /* end of the dashed line */
    out("\n");
    /* one row per process */
    for (i = 0; i < r->n; i++) {
        /* the process for this row */
        const Proc *p = &r->p[idx[i]];
        /* PID, arrival, burst */
        out("P%-7d %8lld %8lld", p->pid, p->arrival, p->burst);
        /* tickets (Lottery only) */
        if (show_tickets) out(" %8d", p->tickets);
        /* completion, turnaround, waiting and response time */
        out(" %11lld %11lld %9lld %9lld\n", p->completion, p->tat, p->wt, p->rt);
    }
}

/* Throughput in processes/ms. On a long schedule it is tiny (9 processes
   in 9,250,000 ms = 0.00000097), and %.4f would show 0.0000, so small values
   are written in scientific notation: 9.730e-07. */
static const char *fmt_throughput(double v, char buf[32])
{
    /* normal values (or 0): 4 decimal places, e.g. 0.2500 */
    if (v == 0 || v >= 0.01) sprintf(buf, "%.4f", v);
    /* tiny values: scientific notation, e.g. 9.730e-07 (= 9.73 x 10^-7) */
    else                     sprintf(buf, "%.3e", v);
    /* give back the text */
    return buf;
}

/* prints the averages and the CPU figures under the table */
static void print_summary(const Result *r)
{
    /* the throughput as text */
    char thr[32];
    /* average turnaround time */
    out("\nAverage turnaround time : %.2f ms\n", r->avg_tat);
    /* average waiting time */
    out("Average waiting time    : %.2f ms\n", r->avg_wt);
    /* average response time */
    out("Average response time   : %.2f ms\n", r->avg_rt);
    /* CPU utilisation, with the busy time and the total time */
    out("CPU utilisation         : %.2f %%  (busy %lld ms of %lld ms)\n",
           r->util, r->busy, r->makespan);
    /* throughput, with the numbers it is computed from */
    out("Throughput              : %s processes/ms  (%d processes in %lld ms)\n",
           fmt_throughput(r->throughput, thr), r->n, r->makespan);
    /* number of context switches */
    out("Context switches        : %d", r->switches);
    /* Round Robin with c > 0: also the time lost switching (switches x c) */
    if (r->cs_cost > 0) out("  (%lld ms spent switching)", (Time) r->switches * r->cs_cost);
    /* end of the line */
    out("\n");
}

/* the full output of one algorithm: title, Gantt chart, table and summary */
static void print_result(const Result *r, int show_tickets)
{
    /* title line with the algorithm name */
    out("\n---------------- %s ----------------\n", r->name);
    /* the timeline */
    print_gantt(r);
    /* the per-process table */
    print_table(r, show_tickets);
    /* the averages */
    print_summary(r);
}

/* prints the order in which the processes first got the CPU, e.g.
   Execution order : P4 -> P1 -> P3 -> P2   (used for SJF) */
static void print_order(const Result *r)
{
    /* loop counter */
    int i;
    /* the label */
    out("Execution order         : ");
    /* every process, in the order it started */
    for (i = 0; i < r->norder; i++)
        /* " -> P4" (no arrow before the first one) */
        out("%sP%d", i ? " -> " : "", r->p[r->order[i]].pid);
    /* end of the line */
    out("\n");
}

/* Round Robin: the order of the time slices (one entry per quantum), read
   from the Gantt chart without the IDLE and CS parts, e.g.
   P1 -> P2 -> P3 -> P1 -> P1 ... (the lab sheet's "Execution order").
   Very long schedules show only the first MAX_SLICES_SHOWN slices. */
#define MAX_SLICES_SHOWN 100

/* prints the Round Robin execution order (one entry per time slice) */
static void print_slice_order(const Result *r)
{
    /* the text of one entry, e.g. "P3" */
    char item[16];
    /* len = entry width; col = current column (the label is 26 wide);
       shown = entries printed; total = all slices counted */
    int i, len, col = 26, shown = 0, total = 0;
    /* the label */
    out("Execution order         : ");
    /* go through the Gantt chart pieces */
    for (i = 0; i < r->nseg; i++) {
        /* skip IDLE and CS pieces: only process slices are listed */
        if (r->seg[i].pid <= 0) continue;
        /* after the first 100, only count the rest (do not print them) */
        if (++total > MAX_SLICES_SHOWN) continue;
        /* the text of the entry */
        sprintf(item, "P%d", r->seg[i].pid);
        /* its width */
        len = (int) strlen(item);
        /* the line would pass 100 characters: arrow, then a new indented line */
        if (shown > 0 && col + 4 + len > 100) { out(" ->\n%26s", ""); col = 26; }
        /* otherwise an arrow between two entries */
        else if (shown > 0)                   { out(" -> "); col += 4; }
        /* print the entry */
        out("%s", item);
        /* move the column on */
        col += len;
        /* one more entry printed */
        shown++;
    }
    /* the Gantt chart itself was cut short: say there is more */
    if (r->truncated)      out(" ... (more slices; see the Gantt chart note)");
    /* only the first 100 were printed: say how many there are */
    else if (total > shown) out(" ... (first %d of %d slices)", shown, total);
    /* end of the line */
    out("\n");
}

/* starved = waited more than 3 x its own burst (returns 1 if starved) */
static int is_starved(const Proc *p) { return p->wt > 3 * p->burst; }

/* The "long process" of Task 2: the STARVED process with the largest burst
   (ties: the one that waited longer). If nobody starved: the largest burst. */
static int find_victim(const Result *r)
{
    /* v = the chosen process (-1 = none yet) */
    int i, v = -1;
    /* look at every process */
    for (i = 0; i < r->n; i++) {
        /* a short name for the process */
        const Proc *p = &r->p[i];
        /* only starved processes count in this loop */
        if (!is_starved(p)) continue;
        /* larger burst wins; equal burst: the one that waited longer */
        if (v == -1 || p->burst > r->p[v].burst ||
            (p->burst == r->p[v].burst && p->wt > r->p[v].wt))
            /* the best candidate so far */
            v = i;
    }
    /* a starved process was found: return it */
    if (v != -1) return v;
    /* nobody starved: look for the process with the largest burst */
    for (i = 0, v = 0; i < r->n; i++)
        /* a larger burst than the best so far? */
        if (r->p[i].burst > r->p[v].burst) v = i;
    /* return it */
    return v;
}

/* ======================== input file ===================================== */

/* strict whole-number parse of one token ("12" ok, "12x" not) */
static int parse_int(const char *s, int *v)
{
    /* end = the place where strtol stopped reading */
    char *end;
    /* convert the text to a number (base 10) */
    long x = strtol(s, &end, 10);
    /* fail if: nothing was read, junk follows the number, or it is too big */
    if (end == s || *end != '\0' || x < -2000000000L || x > 2000000000L) return 0;
    /* store the number */
    *v = (int) x;
    /* success */
    return 1;
}

/* Reads the file but keeps ONLY the fields the algorithm needs:
   PID and burst always, arrival only if need_arrival (otherwise everyone
   arrives at 0), tickets only if need_tickets.
   Each process line is  [PID] Arrival Burst [Tickets]  - PID and Tickets
   are optional, so the lab sheet's plain "arrival burst" lines also work.
   Returns n, or 0 if the file is missing or wrong (the reason is printed). */
static int read_input(const char *file, Proc p[], int need_arrival, int need_tickets)
{
    /* open the file for reading */
    FILE *fp = fopen(file, "r");
    /* line = one line of the file; tok = its words; s = a helper pointer */
    char line[256], *tok[6], *s;
    /* n = number of processes (-1 = not read yet); count = processes read;
       lineno = line number (for error messages); nt = number of words;
       k = word where the numbers start; val = arrival, burst, tickets;
       ok = 1 while the line has no error */
    int n = -1, count = 0, lineno = 0, nt, k, pid, val[3], i, j, ok;

    /* the file could not be opened */
    if (fp == NULL) { out("Cannot open input file '%s'.\n", file); return 0; }
    /* read the file line by line */
    while (fgets(line, sizeof line, fp) != NULL) {
        /* one more line */
        lineno++;
        /* cut the line at '#' (the rest of the line is a comment) */
        if ((s = strchr(line, '#')) != NULL) *s = '\0';
        /* split the line into words (spaces, tabs and commas separate them) */
        nt = 0;
        /* strtok gives the words one at a time (at most 6 are kept) */
        for (s = strtok(line, " \t\r\n,"); s != NULL && nt < 6; s = strtok(NULL, " \t\r\n,"))
            /* store each word */
            tok[nt++] = s;
        /* an empty line: skip it */
        if (nt == 0) continue;

        /* the first value in the file is n */
        if (n < 0) {
            /* it must be a single number from 1 to MAXN */
            if (nt != 1 || !parse_int(tok[0], &n) || n < 1 || n > MAXN) {
                /* explain the error */
                out("%s line %d: the first value must be the number of processes (1..%d).\n",
                       file, lineno, MAXN);
                /* close the file */
                fclose(fp);
                /* report failure */
                return 0;
            }
            /* go on to the process lines */
            continue;
        }
        /* n processes were already read: one more line is an error */
        if (count == n) {
            /* explain the error */
            out("%s line %d: more process lines than n = %d.\n", file, lineno, n);
            /* close the file */
            fclose(fp);
            /* report failure */
            return 0;
        }
        /* without a PID the numbers start at word 0 */
        k = 0;
        /* without a PID the process number is the line order */
        pid = count + 1;
        /* no error so far */
        ok = 1;
        /* the first word starts with P or p: it is the PID, e.g. P3 */
        if (tok[0][0] == 'P' || tok[0][0] == 'p') {
            /* read the number after the P (it must be 1 or more) */
            ok = parse_int(tok[0] + 1, &pid) && pid >= 1;
            /* the numbers start at word 1 */
            k = 1;
        }
        /* arrival and burst start at 0 ... */
        val[0] = val[1] = 0;
        /* ... and tickets are 1 if the line does not give them */
        val[2] = 1;
        /* there must be 2 numbers (arrival burst) or 3 (arrival burst tickets) */
        if (nt - k != 2 && nt - k != 3) ok = 0;
        /* read each number (stop at the first bad one) */
        for (i = 0; ok && i < nt - k; i++) ok = parse_int(tok[k + i], &val[i]);
        /* a bad word, or a value outside the allowed range: */
        if (!ok || val[0] < 0 || val[0] > MAX_ARRIVAL || val[1] < 1 || val[1] > MAX_BURST ||
            val[2] < 1 || val[2] > 1000000) {
            /* show the expected format */
            out("%s line %d: expected  [PID] Arrival Burst [Tickets]   e.g.  P1 4 7 10\n",
                   file, lineno);
            /* show the allowed ranges */
            out("  (arrival 0..%d, burst 1..%d, tickets 1..1000000)\n", MAX_ARRIVAL, MAX_BURST);
            /* close the file */
            fclose(fp);
            /* report failure */
            return 0;
        }
        /* store the process number */
        p[count].pid     = pid;
        /* store the burst time (every algorithm needs it) */
        p[count].burst   = val[1];
        /* arrival only if the algorithm needs it, otherwise all arrive at 0 */
        p[count].arrival = need_arrival ? val[0] : 0;
        /* tickets only if the algorithm needs them (Lottery), otherwise 0 */
        p[count].tickets = need_tickets ? val[2] : 0;
        /* one more process read */
        count++;
    }
    /* finished reading: close the file */
    fclose(fp);
    /* the file must contain exactly n process lines */
    if (n < 0 || count != n) {
        /* explain the error */
        out("'%s' should list %d processes but has %d.\n", file, n < 0 ? 0 : n, count);
        /* report failure */
        return 0;
    }
    /* compare every pair of processes ... */
    for (i = 0; i < n; i++)
        /* ... (each pair only once) */
        for (j = i + 1; j < n; j++)
            /* two processes with the same PID are not allowed */
            if (p[i].pid == p[j].pid) {
                /* explain the error */
                out("Duplicate process ID P%d in '%s'.\n", p[i].pid, file);
                /* report failure */
                return 0;
            }
    /* tell the user which fields were used (teacher requirement 4) */
    out("Read %d processes from %s  (fields used: PID, %sBurst%s)\n", n, file,
           need_arrival ? "Arrival, " : "", need_tickets ? ", Tickets" : "");
    /* success: return the number of processes */
    return n;
}

/* lists the file's processes; returns n, or 0 if the file is not valid */
static int show_input(const char *file)
{
    /* the processes read from the file */
    Proc p[MAXN];
    /* read every field (arrival and tickets too) */
    int n = read_input(file, p, 1, 1), i;
    /* the file is not valid: nothing to show */
    if (n == 0) return 0;
    /* column headings */
    out("\n%-8s %8s %8s %8s\n", "Process", "Arrival", "Burst", "Tickets");
    /* a dashed line */
    out("-----------------------------------\n");
    /* one row per process */
    for (i = 0; i < n; i++)
        /* PID, arrival, burst, tickets */
        out("P%-7d %8lld %8lld %8d\n", p[i].pid, p[i].arrival, p[i].burst, p[i].tickets);
    /* the number of processes */
    return n;
}

/* ---------- random input generator ---------- */
/* Purely random tasks: arrival 0..3n (some overlap, sometimes an idle gap),
   burst 1..10 ms, tickets 1..20. Inputs that must show something special
   (idle gap, starvation, huge bursts ...) are constructed by hand in tests/. */
/* largest random burst time */
#define GEN_MAX_BURST   10
/* largest random number of tickets */
#define GEN_MAX_TICKETS 20

/* fills p[0..n-1] with random processes made from the given seed */
static void task_gen(Proc p[], int n, unsigned long seed)
{
    /* loop counter */
    int i;
    /* start the random generator from the seed */
    rng_seed(seed);
    /* make one process at a time */
    for (i = 0; i < n; i++) {
        /* P1, P2, ... */
        p[i].pid     = i + 1;
        /* random arrival time from 0 to 3n */
        p[i].arrival = rng_range(0, 3 * n);
        /* random burst time from 1 to 10 */
        p[i].burst   = rng_range(1, GEN_MAX_BURST);
        /* random number of tickets from 1 to 20 */
        p[i].tickets = rng_range(1, GEN_MAX_TICKETS);
    }
}

/* n = number of processes entered by the user. A new seed is used every
   time and written into the file, so the same tasks can be made again.
   Returns the seed. */
static unsigned long generate_input(const char *file, int n)
{
    /* the random processes */
    Proc p[MAXN];
    /* loop counter */
    int i;
    /* a new seed every time */
    unsigned long seed = fresh_seed();
    /* the file being written */
    FILE *fp;

    /* make the random processes */
    task_gen(p, n, seed);
    /* open the file for writing (this replaces the old file) */
    fp = fopen(file, "w");
    /* the file could not be written */
    if (fp == NULL) { out("Cannot write '%s'.\n", file); return seed; }
    /* comment lines at the top of the file (they start with #) */
    fprintf(fp, "# CPU Scheduling Lab - random tasks (n = %d, generator seed = %lu)\n", n, seed);
    /* the ranges that were used */
    fprintf(fp, "# arrival 0-%d, burst 1-%d, tickets 1-%d. A new file is made every run.\n",
            3 * n, GEN_MAX_BURST, GEN_MAX_TICKETS);
    /* explain the first line */
    fprintf(fp, "# Line 1: number of processes n\n");
    /* explain the process lines */
    fprintf(fp, "# Next n lines: PID ArrivalTime(ms) BurstTime(ms) Tickets\n");
    /* the first value: n */
    fprintf(fp, "%d\n", n);
    /* one line per process */
    for (i = 0; i < n; i++)
        /* e.g. "P1     10    4    7" */
        fprintf(fp, "P%-3d %4lld %4lld %4d\n", p[i].pid, p[i].arrival, p[i].burst, p[i].tickets);
    /* close (and save) the file */
    fclose(fp);
    /* return the seed so it can be shown to the user */
    return seed;
}

/* returns 1 if the file exists (can be opened), 0 if not */
static int file_exists(const char *file)
{
    /* try to open it */
    FILE *fp = fopen(file, "r");
    /* it could not be opened: it does not exist */
    if (fp == NULL) return 0;
    /* close it again */
    fclose(fp);
    /* it exists */
    return 1;
}

/* ---------- run folders: runs/run_001, runs/run_002, ... ---------- */
/* the folder that holds all run folders */
#define RUNS_DIR "runs"
/* the folder of the current run, e.g. "runs/run_003" */
static char g_run_dir[64];

/* copies a text file line by line; returns 1 on success, 0 on failure */
static int copy_file(const char *from, const char *to)
{
    /* one line of text */
    char line[512];
    /* a = the source file (opened now); b = the copy */
    FILE *a = fopen(from, "r"), *b;
    /* the source cannot be opened */
    if (a == NULL) return 0;
    /* open (create) the copy */
    b = fopen(to, "w");
    /* the copy cannot be created: close the source and fail */
    if (b == NULL) { fclose(a); return 0; }
    /* copy every line */
    while (fgets(line, sizeof line, a) != NULL) fputs(line, b);
    /* close the source */
    fclose(a);
    /* close (and save) the copy */
    fclose(b);
    /* success */
    return 1;
}

/* Every task run gets a NEW folder with input.txt (a copy of the task file)
   and output.txt (everything out() prints until end_run). */
static void start_run(const char *what)
{
    /* path = a file path; when = the date and time as text */
    char path[128], when[64];
    /* the current time */
    time_t now = time(NULL);
    /* k = run number to try; made = 1 once a folder was created */
    int k, made = 0;

    /* create runs/ (it is fine if it already exists) */
    if (MAKE_DIR(RUNS_DIR) != 0 && errno != EEXIST) {
        /* any other error: this run cannot be saved */
        printf("(cannot create the folder '%s' - this run is not saved)\n", RUNS_DIR);
        /* carry on without saving */
        return;
    }
    /* try run_001, run_002, ... until one can be created (the first free one) */
    for (k = 1; k <= 99999 && !made; k++) {
        /* build the name, e.g. runs/run_004 */
        sprintf(g_run_dir, "%s/run_%03d", RUNS_DIR, k);
        /* created: this is our folder */
        if (MAKE_DIR(g_run_dir) == 0) made = 1;
        /* failed for a reason other than "already exists": give up */
        else if (errno != EEXIST) break;
    }
    /* no folder could be created */
    if (!made) { printf("(cannot create a run folder - this run is not saved)\n"); return; }

    /* the path of the input copy */
    sprintf(path, "%s/input.txt", g_run_dir);
    /* save a copy of the input file that this run uses */
    copy_file(g_file, path);
    /* the path of the output file */
    sprintf(path, "%s/output.txt", g_run_dir);
    /* open it: from now on out() also writes into it */
    g_out = fopen(path, "w");
    /* it could not be opened */
    if (g_out == NULL) { printf("(cannot write %s - this run is not saved)\n", path); return; }

    /* the date and time as text, e.g. 2026-11-26 14:05:00 */
    strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", localtime(&now));
    /* the run's header (on the screen and in output.txt) */
    out("\n==================== %s ====================\n", g_run_dir);
    /* when it ran */
    out("Date/time   : %s\n", when);
    /* which input file was used */
    out("Input file  : %s  (copied to %s/input.txt)\n", g_file, g_run_dir);
    /* which task */
    out("Run         : %s\n", what);
    /* the tie-break rule */
    out("Tie-break   : earlier arrival first, then lower process ID\n");
}

/* finishes the current run: closes output.txt and says where it was saved */
static void end_run(void)
{
    /* no run is being saved: nothing to do */
    if (g_out == NULL) return;
    /* mark the end of the file */
    fprintf(g_out, "\n[end of run]\n");
    /* close (and save) output.txt */
    fclose(g_out);
    /* no run is active any more */
    g_out = NULL;
    /* tell the user where the run was saved */
    printf("\nSaved this run in %s/  (input.txt + output.txt)\n", g_run_dir);
}

/* ======================== Task 1 ========================================= */
/* FCFS on the input (showing idle gaps), then the convoy effect: the same
   burst times with the longest job first vs the shortest job first. */

static void task1_fcfs(const char *file)
{
    /* in = the input; longfirst / shortfirst = the two convoy versions */
    Proc in[MAXN], longfirst[MAXN], shortfirst[MAXN];
    /* n = number of processes; gaps = number of idle pieces */
    int n, i, gaps = 0;
    /* total idle time */
    Time idle = 0;

    /* title */
    out("\n========== Task 1: FCFS with idle time ==========\n");
    /* FCFS needs arrival and burst (not tickets) */
    n = read_input(file, in, 1, 0);
    /* bad file: stop this task */
    if (n == 0) return;

    /* run FCFS */
    run_fcfs(in, n, &R1);
    /* print its Gantt chart, table and summary */
    print_result(&R1, 0);
    /* count the idle pieces and add up their lengths */
    for (i = 0; i < R1.nseg; i++)
        /* an idle piece: one more gap, and add its length */
        if (R1.seg[i].pid == SEG_IDLE) { gaps++; idle += R1.seg[i].end - R1.seg[i].start; }
    /* print the idle summary */
    out("CPU idle gaps           : %d  (%lld ms idle in total)\n", gaps, idle);
    /* remind the user of the task's minimum number of processes */
    if (n < 6)     out("Note: Task 1 asks for at least 6 processes; this input has %d.\n", n);
    /* remind the user that the task needs an idle gap */
    if (gaps == 0) out("Note: Task 1 asks for at least one idle gap; this input has none.\n");

    /* convoy effect: same arrival instants + same bursts, two arrival orders */
    /* version A: the longest burst arrives first */
    convoy_variant(in, n, longfirst, 1);
    /* version B: the shortest burst arrives first */
    convoy_variant(in, n, shortfirst, 0);

    /* title of the convoy part */
    out("\n\n========== Convoy effect: same burst times, two arrival orders ==========\n");
    /* explain what is changed */
    out("The arrival instants are kept; only which burst arrives when is changed.\n");
    /* run FCFS on version A */
    run_fcfs(longfirst, n, &R1);
    /* give it a clear name */
    strcpy(R1.name, "FCFS - order A: longest job arrives first");
    /* print it */
    print_result(&R1, 0);
    /* run FCFS on version B */
    run_fcfs(shortfirst, n, &R2);
    /* give it a clear name */
    strcpy(R2.name, "FCFS - order B: shortest job arrives first");
    /* print it */
    print_result(&R2, 0);

    /* a small table comparing A and B */
    out("\n--- Convoy effect summary ---\n");
    /* column headings */
    out("%-28s %9s %9s %9s\n", "Arrival order", "Avg WT", "Avg TAT", "Avg RT");
    /* a dashed line */
    out("----------------------------------------------------------\n");
    /* the row for version A */
    out("%-28s %9.2f %9.2f %9.2f\n", "A: longest job first", R1.avg_wt, R1.avg_tat, R1.avg_rt);
    /* the row for version B */
    out("%-28s %9.2f %9.2f %9.2f\n", "B: shortest job first", R2.avg_wt, R2.avg_tat, R2.avg_rt);
    /* a dashed line */
    out("----------------------------------------------------------\n");
    /* the conclusion, with the difference in average waiting time */
    out("Average waiting time is %.2f ms higher when the long job is at the head:\n"
        "the short jobs queue behind it like cars behind a slow truck (convoy effect).\n",
        R1.avg_wt - R2.avg_wt);
}

/* ======================== Task 2 ========================================= */
/* Plain SJF (to find a starved process), then SJF with aging, then the same
   input with several aging factors. */

static void task2_sjf(const char *file)
{
    /* the input processes */
    Proc in[MAXN];
    /* alpha = aging factor; lj = the long process we follow; starved = how
       many processes starved; idx = process indexes in PID order */
    int n, alpha, lj, i, starved = 0, idx[MAXN];
    /* how much the long process's waiting time drops with aging */
    Time drop;

    /* title */
    out("\n========== Task 2: SJF with aging ==========\n");
    /* SJF needs arrival and burst */
    n = read_input(file, in, 1, 0);
    /* bad file: stop this task */
    if (n == 0) return;
    /* ask for the aging factor (Enter = 5) */
    alpha = read_int("Aging factor alpha", 5, 1, MAX_PARAM);
    /* remind the user of the task's minimum number of processes */
    if (n < 8) out("Note: Task 2 asks for at least 8 processes; this input has %d.\n", n);

    /* plain SJF (no aging) */
    run_sjf(in, n, 0, &R1);
    /* print it */
    print_result(&R1, 0);
    /* and its execution order */
    print_order(&R1);

    /* check EVERY process, not only the one with the largest burst */
    out("\nStarvation check (starved = waited more than 3 x its own burst):\n");
    /* column headings */
    out("%-8s %8s %9s %10s\n", "Process", "Burst", "Waiting", "WT/Burst");
    /* a dashed line */
    out("--------------------------------------\n");
    /* rows in PID order */
    order_by_pid(R1.p, n, idx);
    /* one row per process */
    for (i = 0; i < n; i++) {
        /* the process for this row */
        const Proc *p = &R1.p[idx[i]];
        /* burst, waiting time, their ratio, and a mark if it starved */
        out("P%-7d %8lld %9lld %10.2f%s\n", p->pid, p->burst, p->wt,
               (double) p->wt / p->burst, is_starved(p) ? "   <-- STARVED" : "");
        /* count the starved processes (is_starved gives 1 or 0) */
        starved += is_starved(p);
    }
    /* choose the long process to follow */
    lj = find_victim(&R1);
    /* somebody starved: */
    if (starved)
        /* say which starved process we follow */
        out("Long process followed below: P%d, the starved process with the largest burst.\n",
               R1.p[lj].pid);
    /* nobody starved: */
    else
        /* say that we follow the longest job instead */
        out("No process starved in this input; following the longest job P%d instead.\n",
               R1.p[lj].pid);

    /* SJF with aging */
    run_sjf(in, n, alpha, &R2);
    /* explain the aging rule */
    out("\nAging: effective burst = burst - floor(time waiting / %d)\n", alpha);
    /* print it */
    print_result(&R2, 0);
    /* and its execution order */
    print_order(&R2);

    /* waiting time without aging minus waiting time with aging */
    drop = R1.p[lj].wt - R2.p[lj].wt;
    /* heading of the comparison */
    out("\n--- Effect of aging (alpha = %d) on P%d (burst %lld ms) ---\n", alpha,
           R1.p[lj].pid, R1.p[lj].burst);
    /* its waiting time: before -> after */
    out("Waiting time of P%-3d     : %lld ms -> %lld ms  (%s by %lld ms)\n", R1.p[lj].pid,
           R1.p[lj].wt, R2.p[lj].wt, drop >= 0 ? "drops" : "rises", drop >= 0 ? drop : -drop);
    /* its waiting time / burst: before -> after */
    out("WT / burst of P%-3d       : %.2f -> %.2f\n", R1.p[lj].pid,
           (double) R1.p[lj].wt / R1.p[lj].burst, (double) R2.p[lj].wt / R2.p[lj].burst);
    /* everybody's average waiting time: before -> after */
    out("Average waiting time     : %.2f ms -> %.2f ms  (change %+.2f ms)\n",
           R1.avg_wt, R2.avg_wt, R2.avg_wt - R1.avg_wt);

    /* aging-factor sweep: smaller alpha = faster aging */
    out("\nAging-factor sweep (smaller alpha = faster aging; 'none' = plain SJF):\n");
    /* column headings */
    out("%-8s %14s %10s %10s %10s\n", "alpha", "WT of P", "max WT", "avg WT", "avg TAT");
    /* a dashed line */
    out("------------------------------------------------------\n");
    /* one row per alpha value */
    for (i = 0; i < 7; i++) {
        /* the alpha values that are tried (0 = no aging) */
        static const int sweep[7] = {1, 2, 3, 5, 10, 20, 0};
        /* loop counter */
        int k;
        /* the largest waiting time of any process */
        Time maxwt = 0;
        /* alpha as text ("none" for 0) */
        char label[16];
        /* run SJF with this alpha */
        run_sjf(in, n, sweep[i], &R3);
        /* find the largest waiting time */
        for (k = 0; k < n; k++) if (R3.p[k].wt > maxwt) maxwt = R3.p[k].wt;
        /* alpha as a number ... */
        if (sweep[i] > 0) sprintf(label, "%d", sweep[i]);
        /* ... or "none" */
        else              strcpy(label, "none");
        /* the row: alpha, WT of the long process, max WT, the averages */
        out("%-8s %11lld (P%d) %7lld %10.2f %10.2f\n", label, R3.p[lj].wt, R3.p[lj].pid,
            maxwt, R3.avg_wt, R3.avg_tat);
    }
}

/* ======================== Task 3 ========================================= */
/* Event-driven SRTN compared with SJF, then a stress test with bursts of
   about 1,000,000 ms to show that the event-driven loop stays fast. */

static void task3_srtn(const char *file)
{
    /* in = the input; big = the same input with every time multiplied */
    Proc in[MAXN], big[MAXN];
    /* number of processes, loop counter */
    int n, i;
    /* maxb = the longest burst; K = the multiplier for the stress test */
    Time maxb = 0, K;
    /* the CPU clock reading before the stress test */
    clock_t c0;
    /* the real time the stress test took (ms) */
    double ms;

    /* title */
    out("\n========== Task 3: Event-driven SRTN ==========\n");
    /* SRTN needs arrival and burst */
    n = read_input(file, in, 1, 0);
    /* bad file: stop this task */
    if (n == 0) return;

    /* run SRTN */
    run_srtn(in, n, &R1);
    /* print it */
    print_result(&R1, 0);
    /* how many preemptions happened */
    out("Preemptions             : %d\n", R1.preemptions);
    /* how many events, compared with the steps a 1-ms loop would need */
    out("Events processed        : %ld  (a 1-ms-at-a-time loop would need %lld steps)\n",
           R1.events, R1.makespan);

    /* run non-preemptive SJF on the same input */
    run_sjf(in, n, 0, &R2);
    /* heading */
    out("\n--- Non-preemptive SJF on the same input ---\n");
    /* its Gantt chart */
    print_gantt(&R2);

    /* comparison table: column headings */
    out("\n%-22s %12s %12s %12s %12s %9s\n", "Algorithm", "Avg TAT", "Avg WT", "Avg RT",
           "Preemptions", "Switches");
    /* a dashed line */
    out("-----------------------------------------------------------------------------------\n");
    /* the SRTN row */
    out("%-22s %12.2f %12.2f %12.2f %12d %9d\n", "SRTN", R1.avg_tat, R1.avg_wt, R1.avg_rt,
           R1.preemptions, R1.switches);
    /* the SJF row (SJF never preempts, so 0) */
    out("%-22s %12.2f %12.2f %12.2f %12d %9d\n", "SJF (non-preemptive)", R2.avg_tat, R2.avg_wt,
           R2.avg_rt, 0, R2.switches);

    /* stress test: same workload scaled up to bursts of ~1,000,000 ms */
    /* find the longest burst */
    for (i = 0; i < n; i++)
        /* longer than the longest so far? */
        if (in[i].burst > maxb) maxb = in[i].burst;
    /* the multiplier that makes the longest burst about 1,000,000 ms */
    K = 1000000 / maxb;
    /* bursts already that long: do not shrink them */
    if (K < 1) K = 1;
    /* build the scaled copy */
    for (i = 0; i < n; i++) {
        /* copy the process */
        big[i] = in[i];
        /* arrival x K */
        big[i].arrival *= K;
        /* burst x K */
        big[i].burst   *= K;
    }
    /* read the CPU clock before */
    c0 = clock();
    /* run SRTN on the big input */
    run_srtn(big, n, &R3);
    /* how long it took in real CPU time (ms) */
    ms = 1000.0 * (double) (clock() - c0) / CLOCKS_PER_SEC;
    /* heading with the multiplier */
    out("\n--- Stress test: same input with times x%lld (longest burst = %lld ms) ---\n", K, maxb * K);
    /* its Gantt chart */
    print_gantt(&R3);
    /* its averages */
    out("Average TAT / WT / RT   : %.2f / %.2f / %.2f ms\n", R3.avg_tat, R3.avg_wt, R3.avg_rt);
    /* its preemptions */
    out("Preemptions             : %d\n", R3.preemptions);
    /* the point: millions of ms simulated with only a few events */
    out("Simulated %lld ms of schedule with only %ld events in %.3f ms of real CPU time.\n",
           R3.makespan, R3.events, ms);
}

/* ======================== Task 4 ========================================= */
/* Round Robin with the q and c the user types, then a sweep over
   q = 1, 2, 4, 8, 16 for c = 0 and c = 1, then RR with a huge q vs FCFS. */

/* prints every q that reaches the best value (lowest, or highest if high=1) */
static void best_q_line(const char *metric, const double v[], const int qs[], int m, int high,
                        const char *unit)
{
    /* first = 1 until the first q is printed (to place the commas) */
    int k, first = 1;
    /* the best value so far */
    double best = v[0];
    /* find the best value */
    for (k = 1; k < m; k++)
        /* higher is better if high = 1, otherwise lower is better */
        if (high ? v[k] > best : v[k] < best) best = v[k];
    /* the label */
    out("  best %-16s: q =", metric);
    /* print every q that reaches the best value (there may be ties) */
    for (k = 0; k < m; k++)
        /* equal to the best (allowing for rounding): print it */
        if (fabs(v[k] - best) < 1e-9) { out("%s %d", first ? "" : ",", qs[k]); first = 0; }
    /* the best value itself */
    out("  (%.2f %s)\n", best, unit);
}

/* number of quanta tried in the sweep */
#define NQ 5

/* Lab Task 4: Round Robin, the quantum sweep, and RR with a huge q vs FCFS */
static void task4_rr(const char *file)
{
    /* the quanta tried in the sweep */
    static const int qs[NQ] = {1, 2, 4, 8, 16};
    /* the input processes */
    Proc in[MAXN];
    /* q, c = typed by the user; ci, qi = sweep counters; same = 1 if RR = FCFS */
    int n, q, c, ci, qi, i, same;
    /* context switches for each q */
    int sw[NQ];
    /* maxb = longest burst; cst = time lost switching; mk = makespan */
    Time maxb = 0, cst[NQ], mk[NQ];
    /* average TAT, WT, RT and CPU utilisation for each q */
    double tat[NQ], wt[NQ], rt[NQ], ut[NQ];

    /* title */
    out("\n========== Task 4: Round Robin with context-switch cost ==========\n");
    /* RR needs arrival and burst */
    n = read_input(file, in, 1, 0);
    /* bad file: stop this task */
    if (n == 0) return;
    /* the user types the time quantum (teacher requirement 5) */
    q = read_int("Time quantum q in ms", 4, 1, MAX_PARAM);
    /* and the context-switch cost */
    c = read_int("Context-switch cost c in ms", 0, 0, MAX_PARAM);

    /* run RR with the user's q and c */
    run_rr(in, n, q, c, &R1);
    /* print it */
    print_result(&R1, 0);
    /* and its execution order */
    print_slice_order(&R1);

    /* quantum sweep: c = 0 and c = 1, q = 1, 2, 4, 8, 16 */
    for (ci = 0; ci <= 1; ci++) {
        /* heading for this c */
        out("\n\n=== Quantum sweep, context-switch cost c = %d ms ===\n", ci);
        /* try every q */
        for (qi = 0; qi < NQ; qi++) {
            /* run RR */
            run_rr(in, n, qs[qi], ci, &R2);
            /* the label */
            out("\nq = %d, c = %d  ", qs[qi], ci);
            /* its Gantt chart */
            print_gantt(&R2);
            /* remember the three averages for the table */
            tat[qi] = R2.avg_tat;  wt[qi] = R2.avg_wt;  rt[qi] = R2.avg_rt;
            /* remember the utilisation and the number of switches */
            ut[qi]  = R2.util;     sw[qi] = R2.switches;
            /* time lost switching = switches x c */
            cst[qi] = (Time) R2.switches * ci;
            /* the makespan */
            mk[qi]  = R2.makespan;
        }
        /* heading of the summary table */
        out("\nSummary for c = %d ms (context-switch time is not useful work)\n", ci);
        /* column headings */
        out("%5s %9s %9s %9s %9s %8s %10s %9s\n", "q", "Avg TAT", "Avg WT", "Avg RT",
            "Switches", "CS time", "CPU util", "Makespan");
        /* a dashed line */
        out("------------------------------------------------------------------------\n");
        /* one row per q */
        for (qi = 0; qi < NQ; qi++)
            /* q and its results */
            out("%5d %9.2f %9.2f %9.2f %9d %8lld %9.2f%% %9lld\n", qs[qi], tat[qi], wt[qi], rt[qi],
                sw[qi], cst[qi], ut[qi], mk[qi]);
        /* a dashed line */
        out("------------------------------------------------------------------------\n");
        /* best q for turnaround (lowest) */
        best_q_line("avg turnaround", tat, qs, NQ, 0, "ms");
        /* best q for waiting (lowest) */
        best_q_line("avg waiting", wt, qs, NQ, 0, "ms");
        /* best q for response (lowest) */
        best_q_line("avg response", rt, qs, NQ, 0, "ms");
        /* best q for CPU utilisation (highest) */
        best_q_line("CPU utilisation", ut, qs, NQ, 1, "%");
    }
    /* heading of the explanation */
    out("\nWhy extremes are worse:\n");
    /* small q: many switches, each one wastes c ms ... */
    out(" - very small q: many context switches; with c > 0 each one wastes CPU time,\n");
    /* ... so TAT and WT grow and utilisation drops */
    out("   so TAT and WT grow and CPU utilisation drops.\n");
    /* large q: every job finishes in one turn, so RR behaves like FCFS ... */
    out(" - very large q: every job runs to completion, so RR becomes FCFS: short jobs\n");
    /* ... and short jobs wait behind long ones */
    out("   wait behind long ones (convoy effect) and response time grows.\n");

    /* RR with q > longest burst == FCFS (report question 2) */
    /* find the longest burst */
    for (i = 0; i < n; i++) if (in[i].burst > maxb) maxb = in[i].burst;
    /* RR with a quantum longer than every burst, no switch cost
       (maxb <= MAX_BURST, so maxb + 1 fits in an int) */
    run_rr(in, n, (int) (maxb + 1), 0, &R2);
    /* FCFS on the same input */
    run_fcfs(in, n, &R3);
    /* the same number of Gantt pieces? */
    same = R2.nseg == R3.nseg;
    /* compare the two charts piece by piece */
    for (i = 0; same && i < R2.nseg; i++)
        /* any difference in who, start or end means they are not identical */
        if (R2.seg[i].pid != R3.seg[i].pid || R2.seg[i].start != R3.seg[i].start ||
            R2.seg[i].end != R3.seg[i].end) same = 0;
    /* heading */
    out("\n--- RR with q = %lld (> longest burst %lld), c = 0, vs FCFS ---\n", maxb + 1, maxb);
    /* label of the RR chart */
    out("RR   ");
    /* the RR chart */
    print_gantt(&R2);
    /* label of the FCFS chart */
    out("FCFS ");
    /* the FCFS chart */
    print_gantt(&R3);
    /* the answer */
    out("Result: the two schedules are %s.\n", same ? "IDENTICAL" : "DIFFERENT");
}

/* ======================== Task 5 ========================================= */
/* One logged lottery run, statistics over K seeds, a convergence table,
   and the compensation-tickets bonus. */

/* the most simulations the user may ask for */
#define MAX_LOTTERY_RUNS 10000

/* Bonus: compensation tickets. With CPU-only processes, a process uses part
   of a quantum only on its very last run (and then it is finished), so
   compensation would never change anything. So one I/O-bound process is
   modelled: each time it wins it runs only half of the quantum and then
   gives up the CPU. Its CPU share is compared without / with compensation. */
/* bursts are multiplied by this in the bonus measurement */
#define BONUS_SCALE 10

/* Bonus of Task 5: compares the I/O-bound process's CPU share without and
   with compensation tickets, then shows one sample run with compensation */
static void lottery_bonus(const Proc in[], int n, int q, int seed, int runs)
{
    /* io = the I/O-bound process; use = ms it uses per win; s = seed;
       mode = 0 (without) or 1 (with compensation); total = all tickets */
    int io = 0, use, i, s, mode, total = 0;
    /* quanta won by each process, and all such quanta, for each mode */
    int wins[2][MAXN], allq[2];
    /* CPU ms received by each process, and in total, for each mode */
    Time cpu[2][MAXN], allcpu[2];
    /* the input with every burst x BONUS_SCALE */
    Proc big[MAXN];
    /* lottery options */
    LotOpts o;

    /* heading */
    out("\n\n--- Bonus: compensation tickets ---\n");
    /* with q = 1 nobody can use less than a quantum */
    if (q < 2) {
        /* explain */
        out("Needs q >= 2 (the I/O-bound process must use less than a quantum); skipped.\n");
        /* stop the bonus */
        return;
    }
    /* the process with the fewest tickets becomes the I/O-bound one */
    for (i = 1; i < n; i++)
        /* fewer tickets than the current choice? */
        if (in[i].tickets < in[io].tickets) io = i;
    /* add up all tickets (for the ticket shares) */
    for (i = 0; i < n; i++) total += in[i].tickets;
    /* it uses half of each quantum */
    use = q / 2;
    /* explain the model */
    out("Model: P%d is I/O-bound. Each time it wins it runs only %d of its %d ms quantum\n"
           "(f = %d/%d) and gives up the CPU. With compensation its tickets are multiplied\n"
           "by 1/f = %.2f until it wins again.\n"
           "Measured over seeds 1..%d while all processes were runnable. Bursts are x%d here\n"
           "so that this window lasts long enough to show the long-run shares.\n",
           in[io].pid, use, q, use, q, (double) q / use, runs, BONUS_SCALE);
    /* make the bigger copy of the input */
    for (i = 0; i < n; i++) {
        /* copy the process */
        big[i] = in[i];
        /* burst x 10 (but never above MAX_BURST) */
        big[i].burst = in[i].burst <= MAX_BURST / BONUS_SCALE ? in[i].burst * BONUS_SCALE : MAX_BURST;
    }

    /* run every seed twice: without (0) and with (1) compensation */
    for (mode = 0; mode < 2; mode++) {
        /* reset the counters of each process */
        for (i = 0; i < n; i++) { wins[mode][i] = 0; cpu[mode][i] = 0; }
        /* reset the total number of quanta */
        allq[mode] = 0;
        /* reset the total CPU time */
        allcpu[mode] = 0;
        /* one run per seed */
        for (s = 1; s <= runs; s++) {
            /* options: quantum and this seed */
            o = lot_opts(q, (unsigned) s);
            /* compensation on or off */
            o.compensate = mode;
            /* which process is I/O-bound */
            o.io_idx = io;
            /* how long it runs per win */
            o.io_use = use;
            /* count the wins in these arrays */
            o.wins = wins[mode];  o.allq = &allq[mode];
            /* count the CPU time in these arrays */
            o.cpu = cpu[mode];    o.allcpu = &allcpu[mode];
            /* run the lottery */
            run_lottery(big, n, &o, &R2);
        }
    }
    /* table headings: two groups, without / with compensation */
    out("\n%-8s %8s %8s | %-25s | %-25s\n", "", "", "", "  without compensation", "   with compensation");
    /* second heading line */
    out("%-8s %8s %8s | %11s %13s | %11s %13s\n", "Process", "Tickets", "Share",
           "Wins", "CPU share", "Wins", "CPU share");
    /* a dashed line */
    out("-------------------------------------------------------------------------------\n");
    /* one row per process */
    for (i = 0; i < n; i++)
        /* tickets, ticket share, then win share and CPU share in both modes */
        out("P%-7d %8d %7.2f%% | %10.2f%% %12.2f%% | %10.2f%% %12.2f%%%s\n", in[i].pid,
               in[i].tickets, 100.0 * in[i].tickets / total,
               allq[0]   ? 100.0 * wins[0][i] / allq[0] : 0.0,
               allcpu[0] ? 100.0 * cpu[0][i] / allcpu[0] : 0.0,
               allq[1]   ? 100.0 * wins[1][i] / allq[1] : 0.0,
               allcpu[1] ? 100.0 * cpu[1][i] / allcpu[1] : 0.0,
               i == io ? "  <- I/O-bound" : "");
    /* explain the result */
    out("Without compensation P%d wins about its ticket share of lotteries, but it uses only\n"
           "part of each quantum, so it gets less than its share of CPU time. Compensation raises\n"
           "its chance of winning, which moves its CPU share back towards its ticket share.\n",
           in[io].pid);

    /* heading of the sample run */
    out("\nSample run with compensation (seed %d):\n", seed);
    /* options: quantum and the chosen seed */
    o = lot_opts(q, (unsigned) seed);
    /* compensation on */
    o.compensate = 1;
    /* which process is I/O-bound */
    o.io_idx = io;
    /* how long it runs per win */
    o.io_use = use;
    /* print the log */
    o.show_log = 1;
    /* run it on the normal (not enlarged) input */
    run_lottery(in, n, &o, &R2);
    /* print the result with tickets */
    print_result(&R2, 1);
}

/* Lab Task 5: (a) one logged run, (b) statistics over K seeds,
   (c) convergence table, (d) the compensation-tickets bonus */
static void task5_lottery(const char *file)
{
    /* cm[b][i] = mean TAT of process i after b x 100 runs
       (static: too big for the stack) */
    static double cm[MAX_LOTTERY_RUNS / 100 + 1][MAXN];
    /* the input processes */
    Proc in[MAXN];
    /* runs = K simulations; s = seed; b = batch number; total = all tickets;
       allq = quanta drawn while everyone was runnable; first_below / conv =
       run counts at which the means settled; show = columns shown */
    int n, q, seed, runs, i, s, b, total = 0, allq = 0, conv = -1, first_below = -1, show;
    /* quanta won by each process */
    int wins[MAXN];
    /* lottery options */
    LotOpts o;
    /* sums for mean and standard deviation; change = % change between batches */
    double sum[MAXN], sumsq[MAXN], mean, sd, change, maxchange;

    /* title */
    out("\n========== Task 5: Lottery scheduling ==========\n");
    /* Lottery needs arrival, burst and tickets */
    n = read_input(file, in, 1, 1);
    /* bad file: stop this task */
    if (n == 0) return;
    /* the user types the quantum (Enter = 2) */
    q    = read_int("Lottery time quantum q in ms", 2, 1, MAX_PARAM);
    /* the seed of the run that is logged (Enter = 1) */
    seed = read_int("Seed for the logged run", 1, 0, 2000000000);
    /* how many simulations (Enter = 1000) */
    runs = read_int("Number of simulations (seeds 1..K), K", 1000, 1, MAX_LOTTERY_RUNS);

    /* (a) heading */
    out("\n(a) One run with seed %d. Execution log (tickets numbered in process-ID order):\n", seed);
    /* options for the logged run */
    o = lot_opts(q, (unsigned) seed);
    /* print every draw */
    o.show_log = 1;
    /* run it */
    run_lottery(in, n, &o, &R1);
    /* print the result with tickets */
    print_result(&R1, 1);

    /* (b) statistics over seeds 1..runs */
    /* reset the sums and counters, and add up all tickets */
    for (i = 0; i < n; i++) { sum[i] = sumsq[i] = 0; wins[i] = 0; total += in[i].tickets; }
    /* one simulation per seed */
    for (s = 1; s <= runs; s++) {
        /* options with this seed */
        o = lot_opts(q, (unsigned) s);
        /* count the wins here */
        o.wins = wins;
        /* and the quanta drawn while everyone was runnable */
        o.allq = &allq;
        /* run it (no log) */
        run_lottery(in, n, &o, &R2);
        /* add each process's TAT to the sums */
        for (i = 0; i < n; i++) {
            /* sum of the TATs (for the mean) */
            sum[i]   += R2.p[i].tat;
            /* sum of the squared TATs (for the standard deviation) */
            sumsq[i] += (double) R2.p[i].tat * R2.p[i].tat;
        }
        /* after every 100 runs, store the mean so far (convergence table) */
        if (s % 100 == 0)
            /* the mean TAT of each process after s runs */
            for (i = 0; i < n; i++) cm[s / 100][i] = sum[i] / s;
    }

    /* (b) heading */
    out("\n\n(b) %d simulations (seeds 1..%d, q = %d)\n", runs, runs, q);
    /* column headings */
    out("%-8s %8s %13s %17s %10s %9s\n", "Process", "Tickets", "Ticket share",
           "Quanta won (*)", "Mean TAT", "Std dev");
    /* a dashed line */
    out("--------------------------------------------------------------------\n");
    /* one row per process */
    for (i = 0; i < n; i++) {
        /* the mean TAT */
        mean = sum[i] / runs;
        /* sample standard deviation = sqrt((sum of squares - runs x mean^2) / (runs - 1)) */
        sd   = runs > 1 ? sqrt(fabs(sumsq[i] - runs * mean * mean) / (runs - 1)) : 0.0;
        /* tickets, ticket share, share of quanta won, mean TAT, std dev */
        out("P%-7d %8d %12.2f%% %16.2f%% %10.2f %9.2f\n", in[i].pid, in[i].tickets,
               100.0 * in[i].tickets / total,
               allq > 0 ? 100.0 * wins[i] / allq : 0.0, mean, sd);
    }
    /* the footnote for the (*) column */
    out("(*) share of the %d quanta drawn while all %d processes were runnable at once\n", allq, n);
    /* special case: the processes were never all runnable together */
    if (allq == 0)
        /* explain */
        out("    (the arrivals never let all processes be runnable at the same time)\n");

    /* (c) convergence: cumulative mean after every 100 runs */
    /* fewer than 200 runs: nothing to compare */
    if (runs / 100 < 2) {
        /* say why it is skipped */
        out("\n(c) Convergence table skipped: it needs at least 200 simulations.\n");
    /* enough runs: */
    } else {
        /* at most 10 process columns (keeps the table readable) */
        show = n < 10 ? n : 10;
        /* heading */
        out("\n(c) Convergence of the mean TAT (cumulative mean after each batch of 100 runs):\n");
        /* a note when some columns are hidden */
        if (show < n) out("(columns for the first %d processes; Max change is over all %d)\n", show, n);
        /* first heading: Runs */
        out("%6s", "Runs");
        /* one heading per process shown */
        for (i = 0; i < show; i++) out("  %6s%-2d", "P", in[i].pid);
        /* the last heading */
        out("  %10s\n", "Max change");
        /* one row per batch of 100 runs */
        for (b = 1; b <= runs / 100; b++) {
            /* the biggest % change of any process in this batch */
            maxchange = 0;
            /* the number of runs so far */
            out("%6d", b * 100);
            /* go through every process */
            for (i = 0; i < n; i++) {
                /* print its mean (only for the columns shown) */
                if (i < show) out("  %8.2f", cm[b][i]);
                /* from the 2nd batch on, compare with the previous batch */
                if (b > 1) {
                    /* % change of its mean since the previous batch */
                    change = 100.0 * fabs(cm[b][i] - cm[b - 1][i]) / cm[b - 1][i];
                    /* keep the biggest change */
                    if (change > maxchange) maxchange = change;
                }
            }
            /* print the biggest change ... */
            if (b > 1) out("  %9.3f%%\n", maxchange);
            /* ... (the first batch has nothing to compare with) */
            else       out("  %10s\n", "-");
            /* every change is below 1%: */
            if (b > 1 && maxchange < 1.0) {
                /* remember the first time this happened */
                if (first_below == -1) first_below = b * 100;
                /* the start of a stretch that stays below 1% */
                if (conv == -1)        conv = b * 100;
            /* a change of 1% or more: */
            } else if (b > 1) {
                /* the stretch is broken; it has to start again */
                conv = -1;
            }
        }
        /* the change dropped below 1% at some point: */
        if (first_below != -1)
            /* say when it first happened */
            out("Change first dropped below 1%% at %d runs.\n", first_below);
        /* it stayed below 1% until the end: */
        if (conv != -1)
            /* converged from this many runs on */
            out("Every mean TAT stayed within 1%% between successive batches from %d runs on.\n", conv);
        /* it never settled: */
        else
            /* say so */
            out("The mean TATs did not settle within 1%% in %d runs.\n", runs);
    }

    /* (d) the bonus part */
    lottery_bonus(in, n, q, seed, runs);
}

/* ======================== Task 6 ========================================= */
/* The integrated program: run one algorithm on its own, or all of them on
   the same input followed by one comparison table. */

/* one row of the comparison table */
typedef struct { char name[64]; double tat, wt, rt, util, thr, cs; } Row;

/* adds one algorithm's results to the table as a new row */
static void add_row(Row rows[], int *nr, const Result *r)
{
    /* the algorithm name */
    strcpy(rows[*nr].name, r->name);
    /* average turnaround time */
    rows[*nr].tat  = r->avg_tat;
    /* average waiting time */
    rows[*nr].wt   = r->avg_wt;
    /* average response time */
    rows[*nr].rt   = r->avg_rt;
    /* CPU utilisation */
    rows[*nr].util = r->util;
    /* throughput */
    rows[*nr].thr  = r->throughput;
    /* context switches */
    rows[*nr].cs   = r->switches;
    /* one more row */
    (*nr)++;
}

/* prints the algorithm(s) with the lowest value of one metric:
   metric 0 = turnaround, 1 = waiting, 2 = response */
static void print_best(const Row rows[], int nr, int metric, const char *label)
{
    /* first = 1 until the first name is printed (to place the commas) */
    int i, first = 1;
    /* best = the lowest value; v = the value of the current row */
    double best = 0, v;
    /* find the lowest value */
    for (i = 0; i < nr; i++) {
        /* take the chosen metric from this row */
        v = metric == 0 ? rows[i].tat : metric == 1 ? rows[i].wt : rows[i].rt;
        /* the first row, or lower than the best so far */
        if (i == 0 || v < best) best = v;
    }
    /* the label */
    out("Best %-22s: ", label);
    /* print every algorithm that reaches it (ties are all shown) */
    for (i = 0; i < nr; i++) {
        /* the chosen metric of this row */
        v = metric == 0 ? rows[i].tat : metric == 1 ? rows[i].wt : rows[i].rt;
        /* equal to the best (allowing for rounding): print its name */
        if (v < best + 1e-9) { out("%s%s", first ? "" : ", ", rows[i].name); first = 0; }
    }
    /* the value itself */
    out("  (%.2f ms)\n", best);
}

/* Lab Task 6: every algorithm on the same input, then one comparison table */
static void compare_all(const char *file)
{
    /* the input processes */
    Proc in[MAXN];
    /* the table rows */
    Row rows[10];
    /* q1, q2 = two RR quanta; c = switch cost; ql = lottery quantum;
       runs = lottery seeds to average; alpha = aging factor; nr = rows */
    int n, q1, q2, c, ql, seed, runs, alpha, s, nr = 0, i;
    /* sums over the lottery runs (w2 = sum of squared WT, for the std dev) */
    double t = 0, w = 0, w2 = 0, r = 0, u = 0, th = 0, cs = 0, sd;
    /* name = the lottery row's name; thr = throughput as text */
    char name[64], thr[32];
    /* lottery options */
    LotOpts o;

    /* title */
    out("\n========== Task 6: all five algorithms on the same input ==========\n");
    /* every field is needed (Lottery uses the tickets) */
    n = read_input(file, in, 1, 1);
    /* bad file: stop */
    if (n == 0) return;
    /* the first RR quantum (Enter = 2) */
    q1    = read_int("First Round Robin quantum in ms", 2, 1, MAX_PARAM);
    /* the second RR quantum (Enter = 4) */
    q2    = read_int("Second Round Robin quantum in ms", 4, 1, MAX_PARAM);
    /* the RR context-switch cost (Enter = 0) */
    c     = read_int("Round Robin context-switch cost c in ms", 0, 0, MAX_PARAM);
    /* the lottery quantum (Enter = 2) */
    ql    = read_int("Lottery time quantum in ms", 2, 1, MAX_PARAM);
    /* the seed of the logged lottery run (Enter = 1) */
    seed  = read_int("Lottery seed for the detailed log", 1, 0, 2000000000);
    /* how many seeds the lottery row averages (Enter = 100) */
    runs  = read_int("Lottery: average over seeds 1..K, K", 100, 1, MAX_LOTTERY_RUNS);
    /* an extra SJF-with-aging row if alpha > 0 (Enter = 0: no extra row) */
    alpha = read_int("SJF aging factor alpha (0 = no extra aging row)", 0, 0, MAX_PARAM);

    /* every algorithm in full: Gantt chart, table and summary */
    /* FCFS: run it, print it, add it to the table */
    run_fcfs(in, n, &R1);       print_result(&R1, 0); add_row(rows, &nr, &R1);
    /* SJF: run, print, add */
    run_sjf(in, n, 0, &R1);     print_result(&R1, 0); add_row(rows, &nr, &R1);
    /* SJF with aging, only if alpha > 0 */
    if (alpha > 0) { run_sjf(in, n, alpha, &R1); print_result(&R1, 0); add_row(rows, &nr, &R1); }
    /* SRTN: run, print, add */
    run_srtn(in, n, &R1);       print_result(&R1, 0); add_row(rows, &nr, &R1);
    /* RR with the first quantum: run, print, execution order, add */
    run_rr(in, n, q1, c, &R1);  print_result(&R1, 0); print_slice_order(&R1); add_row(rows, &nr, &R1);
    /* RR with the second quantum: run, print, execution order, add */
    run_rr(in, n, q2, c, &R1);  print_result(&R1, 0); print_slice_order(&R1); add_row(rows, &nr, &R1);

    /* Lottery: one run with the chosen seed, with its log */
    out("\nLottery execution log (seed %d):\n", seed);
    /* options for that run */
    o = lot_opts(ql, (unsigned) seed);
    /* print every draw */
    o.show_log = 1;
    /* run it */
    run_lottery(in, n, &o, &R1);
    /* print it with tickets */
    print_result(&R1, 1);
    /* more than one seed: the table shows the mean over all of them */
    if (runs > 1) {
        /* say so */
        out("(The comparison table below uses the MEAN over seeds 1..%d, not only this run.)\n", runs);
        /* one run per seed */
        for (s = 1; s <= runs; s++) {
            /* options with this seed */
            o = lot_opts(ql, (unsigned) s);
            /* run it (no log) */
            run_lottery(in, n, &o, &R1);
            /* add up the averages (and the squared WT, for the std dev) */
            t += R1.avg_tat; w += R1.avg_wt; w2 += R1.avg_wt * R1.avg_wt; r += R1.avg_rt;
            /* add up utilisation, throughput and switches */
            u += R1.util; th += R1.throughput; cs += R1.switches;
        }
        /* the row's name, e.g. "Lottery (q=2, mean of 100)" */
        sprintf(name, "Lottery (q=%d, mean of %d)", ql, runs);
        /* put the name into the row */
        strcpy(rows[nr].name, name);
        /* the means of TAT, WT and RT */
        rows[nr].tat = t / runs;  rows[nr].wt = w / runs;   rows[nr].rt = r / runs;
        /* the means of utilisation, throughput and switches */
        rows[nr].util = u / runs; rows[nr].thr = th / runs; rows[nr].cs = cs / runs;
        /* one more row */
        nr++;
    /* only one seed: */
    } else {
        /* use that single run as the row */
        add_row(rows, &nr, &R1);
    }

    /* title of the comparison table */
    out("\n\n========== Comparison on %s (all times in ms) ==========\n", file);
    /* column headings */
    out("%-32s %9s %9s %9s %10s %12s %9s\n", "Algorithm", "Avg TAT", "Avg WT", "Avg RT",
           "CPU util", "Throughput", "Switches");
    /* a dashed line */
    out("-----------------------------------------------------------------------------------------------\n");
    /* one row per algorithm */
    for (i = 0; i < nr; i++)
        /* name, the averages, utilisation, throughput and switches */
        out("%-32s %9.2f %9.2f %9.2f %9.2f%% %12s %9.2f\n", rows[i].name, rows[i].tat,
               rows[i].wt, rows[i].rt, rows[i].util, fmt_throughput(rows[i].thr, thr), rows[i].cs);
    /* an empty line */
    out("\n");
    /* the best algorithm for average turnaround */
    print_best(rows, nr, 0, "average turnaround");
    /* the best for average waiting */
    print_best(rows, nr, 1, "average waiting");
    /* the best for average response */
    print_best(rows, nr, 2, "average response");
    /* show how much the lottery's average WT changes from seed to seed */
    if (runs > 1) {
        /* sample standard deviation of the average WT */
        sd = sqrt(fabs(w2 - w * w / runs) / (runs - 1));
        /* print it */
        out("  (Lottery: standard deviation of the average WT across the %d seeds = %.2f ms)\n", runs, sd);
    }
}

/* Task 6 menu: run one algorithm on its own, or all five */
static void task6_integrated(const char *file)
{
    /* names for the run header (the index is the menu choice) */
    static const char *names[7] = {"", "FCFS", "SJF (non-preemptive)", "SRTN",
                                   "Round Robin", "Lottery", "Lab Task 6 - all five + comparison"};
    /* the input processes */
    Proc in[MAXN];
    /* ch = menu choice; q, c, seed = settings typed by the user */
    int ch, n, q, c, seed;
    /* text for the run header */
    char what[96];
    /* lottery options */
    LotOpts o;

    /* sub-menu title */
    printf("\n========== Task 6: Integrated program ==========\n");
    /* the five algorithms */
    printf(" 1. FCFS\n 2. SJF\n 3. SRTN\n 4. Round Robin\n 5. Lottery\n");
    /* "all five" and "back" */
    printf(" 6. ALL five in a row + comparison table\n 0. Back\n");
    /* read the choice (Enter = 6) */
    ch = read_int("Choose an algorithm", 6, 0, 6);
    /* 0 = back to the main menu (no run folder is made) */
    if (ch == 0) return;

    /* e.g. "Task 6 - FCFS" */
    sprintf(what, "Task 6 - %s", names[ch]);
    /* new runs/run_NNN folder */
    start_run(what);
    /* run what was chosen */
    switch (ch) {
    /* FCFS on its own */
    case 1:
        /* read arrival + burst; stop if the file is bad */
        if ((n = read_input(file, in, 1, 0)) == 0) return;
        /* run FCFS */
        run_fcfs(in, n, &R1);
        /* print it */
        print_result(&R1, 0);
        /* finished */
        break;
    /* SJF on its own */
    case 2:
        /* read arrival + burst; stop if the file is bad */
        if ((n = read_input(file, in, 1, 0)) == 0) return;
        /* run SJF without aging */
        run_sjf(in, n, 0, &R1);
        /* print it */
        print_result(&R1, 0);
        /* and its execution order */
        print_order(&R1);
        /* finished */
        break;
    /* SRTN on its own */
    case 3:
        /* read arrival + burst; stop if the file is bad */
        if ((n = read_input(file, in, 1, 0)) == 0) return;
        /* run SRTN */
        run_srtn(in, n, &R1);
        /* print it */
        print_result(&R1, 0);
        /* and its number of preemptions */
        out("Preemptions             : %d\n", R1.preemptions);
        /* finished */
        break;
    /* Round Robin on its own */
    case 4:
        /* read arrival + burst; stop if the file is bad */
        if ((n = read_input(file, in, 1, 0)) == 0) return;
        /* the user types the quantum (teacher requirement 5) */
        q = read_int("Time quantum q in ms", 4, 1, MAX_PARAM);
        /* and the context-switch cost */
        c = read_int("Context-switch cost c in ms", 0, 0, MAX_PARAM);
        /* run RR */
        run_rr(in, n, q, c, &R1);
        /* print it */
        print_result(&R1, 0);
        /* and its execution order */
        print_slice_order(&R1);
        /* finished */
        break;
    /* Lottery on its own */
    case 5:
        /* read arrival + burst + tickets; stop if the file is bad */
        if ((n = read_input(file, in, 1, 1)) == 0) return;
        /* the user types the quantum */
        q    = read_int("Time quantum q in ms", 2, 1, MAX_PARAM);
        /* and the seed */
        seed = read_int("Random seed", 1, 0, 2000000000);
        /* heading of the log */
        out("\nExecution log:\n");
        /* options: quantum and seed */
        o = lot_opts(q, (unsigned) seed);
        /* print every draw */
        o.show_log = 1;
        /* run it */
        run_lottery(in, n, &o, &R1);
        /* print it with tickets */
        print_result(&R1, 1);
        /* finished */
        break;
    /* all five + comparison table */
    case 6:
        /* run everything */
        compare_all(file);
        /* finished */
        break;
    }
}

/* ======================== main menu ====================================== */

/* ends the program: closes the open run and says goodbye */
static void quit_program(void)
{
    /* close output.txt if a run is open */
    end_run();
    /* goodbye (teacher requirement 6: the next run makes a new input.txt) */
    printf("\nGoodbye! The next run will generate a new %s.\n", DEFAULT_FILE);
    /* stop the program */
    exit(0);
}

/* ask the user for the number of processes, then write a new random input.txt */
static void new_input_from_user(void)
{
    /* the seed that was used */
    unsigned long seed;
    /* teacher requirement 1: the user types n (Enter = 6) */
    int n = read_int("Number of processes (1-100)", 6, 1, MAXN);
    /* write the random input file */
    seed = generate_input(DEFAULT_FILE, n);
    /* the menu now uses input.txt */
    strcpy(g_file, DEFAULT_FILE);
    /* tell the user what was made */
    printf("Generated a new %s: %d random processes (generator seed %lu).\n",
           DEFAULT_FILE, n, seed);
    /* a small n: remind the user of the task minimums */
    if (n < 8)
        /* the reminder */
        printf("Note: Task 1 asks for at least 6 processes and Task 2 for at least 8.\n");
    /* a tip about the hand-made test files */
    printf("Random tasks rarely show an idle gap or starvation; the hand-made inputs in\n"
           "tests/ do (e.g. ./scheduler tests/task2_starvation.txt).\n");
}

/* the program starts here. argc = number of words on the command line,
   argv = those words (argv[1] is the input file name, if one was given) */
int main(int argc, char *argv[])
{
    /* run header names for menu choices 1-5 (index = choice) */
    static const char *names[6] = {"", "Lab Task 1 - FCFS with idle time and convoy effect",
                                   "Lab Task 2 - SJF starvation and aging",
                                   "Lab Task 3 - event-driven SRTN vs SJF",
                                   "Lab Task 4 - Round Robin quantum / context-switch sweep",
                                   "Lab Task 5 - Lottery statistics"};
    /* the menu choice */
    int ch;

    /* program title */
    printf("==================== CPU Scheduling Lab ====================\n");
    /* where the runs are saved */
    printf("Every task you run is saved in a new folder %s/run_NNN/\n", RUNS_DIR);
    /* a file name was given, e.g. ./scheduler tests/challenge.txt */
    if (argc > 1) {
        /* use that file */
        strncpy(g_file, argv[1], sizeof g_file - 1);
        /* it must exist, otherwise stop with an error code */
        if (!file_exists(g_file)) { printf("Input file '%s' not found.\n", g_file); return 1; }
    /* no file name given: */
    } else {
        /* ask for n and make a new random input.txt (teacher requirement 1) */
        new_input_from_user();
    }
    /* show the file; if it is not valid, stop before the menu */
    if (show_input(g_file) == 0) {
        /* tell the user to fix the file */
        printf("\nPlease fix '%s' and run the program again.\n"
               "Format: first line n, then n lines   [PID] Arrival Burst [Tickets]\n", g_file);
        /* stop with an error code */
        return 1;
    }

    /* the menu repeats until the user chooses 0 (teacher requirement 3) */
    for (;;) {
        /* menu title */
        printf("\n==================== CPU Scheduling Lab ====================\n");
        /* the input file in use */
        printf("Input file: %s\n", g_file);
        /* option 1 */
        printf(" 1. Task 1 - FCFS with idle time + convoy effect\n");
        /* option 2 */
        printf(" 2. Task 2 - SJF with aging\n");
        /* option 3 */
        printf(" 3. Task 3 - Event-driven SRTN\n");
        /* option 4 */
        printf(" 4. Task 4 - Round Robin with context-switch cost\n");
        /* option 5 */
        printf(" 5. Task 5 - Lottery scheduling + statistics\n");
        /* option 6 */
        printf(" 6. Task 6 - Integrated program / compare all\n");
        /* option 7 */
        printf(" 7. Show input file\n");
        /* option 8 */
        printf(" 8. Generate a new %s now (enter the number of processes)\n", DEFAULT_FILE);
        /* option 0 */
        printf(" 0. Exit\n");
        /* read the choice (no default: something must be typed) */
        ch = read_int("Select a task", -1, 0, 8);

        /* tasks 1-5: start a new runs/run_NNN folder (Task 6 starts its own) */
        if (ch >= 1 && ch <= 5) start_run(names[ch]);
        /* do what was chosen */
        switch (ch) {
        /* 0: exit the program */
        case 0: quit_program(); break;
        /* 1: Task 1 */
        case 1: task1_fcfs(g_file); break;
        /* 2: Task 2 */
        case 2: task2_sjf(g_file); break;
        /* 3: Task 3 */
        case 3: task3_srtn(g_file); break;
        /* 4: Task 4 */
        case 4: task4_rr(g_file); break;
        /* 5: Task 5 */
        case 5: task5_lottery(g_file); break;
        /* 6: Task 6 sub-menu */
        case 6: task6_integrated(g_file); break;
        /* 7: list the input file */
        case 7: show_input(g_file); break;
        /* 8: make a new input.txt now */
        case 8:
            /* ask for n and generate the file */
            new_input_from_user();
            /* show the new file */
            show_input(g_file);
            /* finished */
            break;
        }
        /* close the run folder and say where it was saved */
        end_run();
        /* wait for Enter before showing the menu again */
        pause_enter();
    }
    /* never reached: the program ends through quit_program() */
    return 0;
}
