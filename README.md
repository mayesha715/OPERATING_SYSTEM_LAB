# Enhanced Custom Shell

## Assignment
Operating Systems Lab 1 — Building an Enhanced Custom Shell

## Files
- `main.c` — complete custom shell implementation.
- `build_and_test.sh` — compiles the shell with GCC and runs automated tests.
- `README.md` — compilation, system-call mapping, features, and tests.

## Compilation

```bash
gcc -Wall -o myshell main.c
```

The included test script uses the same required compilation form:

```bash
./build_and_test.sh
```

## Running

```bash
./myshell
```

### Shell root

The folder that contains `main.c` is the shell's **root directory**, shown as `/`. At start-up the shell looks for `main.c`:

1. in the folder that holds the `myshell` program, then in each folder above it;
2. in the folder the shell was started from, then in each folder above it.

If `main.c` is not found, the shell prints a warning and uses the folder that holds `myshell`.

```text
Real folder: /home/user/62_SH_01        Shell path: /
Real folder: /home/user/62_SH_01/docs   Shell path: /docs
```

- `pwd` and the prompt show paths relative to the root, and `$PWD` matches `pwd`.
- `/` and `~` both mean the root, and `..` never goes above it. `cd` with no argument goes to the root.
- Folders outside the root cannot be reached: `cd /tmp` looks for `62_SH_01/tmp`. `cd` also refuses symbolic links that lead outside the root.
- The same rules apply to every built-in file command (`ls`, `cat`, `mkdir`, `touch`, `rm`, `cp`, `mv`) and to redirection targets, so `ls /` lists the root and `cat /docs/a.txt` reads `62_SH_01/docs/a.txt`.
- External programs (`wc`, `grep`, `sort`, …) receive `/…` and `~…` arguments translated the same way.
- Launched from a folder inside the root, the shell starts there; launched from anywhere else, it starts at the root.

All of this goes through one function, `resolve_path()`, which turns a path typed by the user into a real path inside the root before any system call uses it.

Limitations: a true jail needs `chroot()`, which requires root privileges. So external programs may print the translated real path (for example `wc -c /a.txt`), and file commands other than `cd` follow symbolic links that point outside the root.

## Required Commands and System Calls

| Command | Implementation / System Calls |
|---|---|
| `pwd` | `getcwd()`; printed relative to the shell root |
| `ls` | `opendir()`, `readdir()`, `closedir()`, `stat()` |
| `cd` | Builtin in parent process; `chdir()`, `getcwd()`; path resolved inside the shell root; `setenv()` updates `$PWD` |
| `whoami` | `getuid()`, `getpwuid()` |
| `uname` | `uname()` |
| `mkdir` | `mkdir()` |
| `touch` | `open()` with `O_CREAT`; `utimensat()` for timestamp update |
| `rm` | `unlink()` for files and `rmdir()` for empty directories |
| `cp` | `open()`, `read()`, `write()`, `close()` |
| `mv` | `rename()` |
| `cat` | `open()`, `read()`, `write()`, `close()` |
| `echo` | Builtin; environment variables such as `$PATH` are expanded using `getenv()` |
| `uptime` | Reads `/proc/uptime` and `/proc/loadavg` with file APIs |
| `meminfo` | Reads and parses `/proc/meminfo` |
| `help` | Builtin; prints shell command documentation |
| `exit` | Builtin; exits the shell with a supplied status from 0–255 |

No `system()` call is used. Manual utilities are implemented directly rather than invoking standard shell binaries.

## Process Management

External commands use:
- `fork()` to create a child process.
- `execvp()` to execute the requested external program.
- `waitpid()` for foreground commands.
- `waitpid(..., WNOHANG)` to reap completed background processes without blocking.

The required builtins `cd`, `echo`, `help`, and `exit`, plus `history`, are evaluated in the main parent shell process.

## Command Parsing

The parser supports multiple command-line arguments, for example:

```bash
ls -l /usr/bin
cp source.txt destination.txt
```

It recognizes:
- normal arguments
- quoted strings using single or double quotes
- `|`
- `<`
- `>`
- `>>`
- `&`

Operators work with or without spaces around them, so `echo hi>a.txt` and `ls|wc -l` behave like `echo hi > a.txt` and `ls | wc -l`.

An unknown command prints `myshell: <name>: command not found`. Invalid commands, missing arguments, invalid operators, and file-access errors produce clear diagnostics using `perror()`, `strerror()`, or explicit error messages.

## Advanced Features

### 1. Command Piping

One pipe is supported:

```bash
ls -l | wc -l
cat file.txt | grep hello
```

Implemented with `pipe()`, `dup2()`, `fork()`, `execvp()`, and `waitpid()`.

### 2. I/O Redirection

Overwrite output:

```bash
echo Hello > output.txt
```

Append output:

```bash
echo World >> output.txt
```

Redirect input:

```bash
cat < output.txt
```

Implemented using `open()` and `dup2()`.

### 3. Background Execution

Append `&` to execute without waiting:

```bash
sleep 5 &
```

The parent immediately displays the next prompt and later reports/reaps completed background processes.

### 4. Command History

The shell maintains up to 100 commands in memory:

```bash
history
history -c
```

`history` shows the numbered list and `history -c` clears it. `history` runs inside the shell process, like `cd`. A child process would have only a copy of the list, so `history -c` there would not clear the shell's real history.

## Useful Examples

```bash
pwd
ls
ls -l
cd docs
cd ..
cd
whoami
uname -a
mkdir test
touch test/a.txt
echo Hello > test/a.txt
cat test/a.txt
echo World >> test/a.txt
cat < test/a.txt
cp test/a.txt test/b.txt
mv test/b.txt test/c.txt
rm test/c.txt
rmdir test
uptime
meminfo
ls | wc -l
sleep 3 &
history
help
exit
```

## Automated Tests

Run:

```bash
./build_and_test.sh
```

The script tests:
- compilation
- `pwd` prints `/` at the shell root
- the shell starts in its launch folder when that is inside the root, and at the root otherwise
- the root is the folder containing `main.c`, even when `myshell` is in another folder; without `main.c`, the shell warns and uses its own folder
- `echo`
- `whoami` and `uname`
- directory/file operations
- output and input redirection
- piping
- operators written without spaces (`echo Hello>a.txt`, `cat<a.txt|wc -l`, `sleep 1&`)
- `command not found` message for unknown commands
- `history` and `history -c`
- background execution
- `cd` with `..`, `/`, `~`, and no argument never leaves the root; `cd /tmp` fails because there is no `tmp` inside the root
- `ls`, `cat`, and output redirection resolve `/…` and `..` paths inside the root


