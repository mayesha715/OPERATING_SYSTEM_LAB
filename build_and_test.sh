#!/bin/bash
set -e

echo "[1/3] Compiling..."
gcc -Wall -Wextra -std=c11 -o myshell main.c
echo "Compilation successful."

echo "[2/3] Running automated tests..."
rm -rf shell_test_tmp
mkdir shell_test_tmp

# Strip shell prompts ("myshell:<dir>$ ") so only command output remains
strip_prompts() { sed 's/^\(myshell:[^$]*\$ \)*//' "$1"; }

ROOT=$(pwd -P)

# The folder containing main.c is the shell root, shown as "/"
printf 'pwd\nexit\n' | ./myshell > test_pwd.out
strip_prompts test_pwd.out | grep -qxF "/" && echo "PASS: pwd" || { echo "FAIL: pwd"; exit 1; }

# Launched from a folder inside the root, the shell starts there
(cd shell_test_tmp && printf 'pwd\nexit\n' | ../myshell) > test_start.out
strip_prompts test_start.out | grep -qxF "/shell_test_tmp" && echo "PASS: starts in launch folder" || { echo "FAIL: starts in launch folder"; exit 1; }

# Launched from outside the root, the shell starts at the root
(cd / && printf 'pwd\nls\nexit\n' | "$ROOT/myshell") > test_outside.out
strip_prompts test_outside.out | grep -qxF "/" && grep -q 'main\.c' test_outside.out && echo "PASS: starts at root when launched outside it" || { echo "FAIL: starts at root when launched outside it"; exit 1; }

# The root is found from main.c even when myshell is in another folder;
# with no main.c anywhere, the shell warns and uses its own folder
OUT=$(mktemp -d)
cp myshell "$OUT/"
(cd shell_test_tmp && printf 'pwd\nls ..\nexit\n' | "$OUT/myshell") > test_mainc.out 2>&1
(cd "$OUT" && printf 'pwd\nexit\n' | "$OUT/myshell") > test_nomainc.out 2>&1
rm -rf "$OUT"
strip_prompts test_mainc.out | grep -qxF "/shell_test_tmp" && grep -q 'main\.c' test_mainc.out && echo "PASS: root is the folder containing main.c" || { echo "FAIL: root is the folder containing main.c"; exit 1; }
grep -qF 'main.c not found' test_nomainc.out && strip_prompts test_nomainc.out | grep -qxF "/" && echo "PASS: warning when main.c is missing" || { echo "FAIL: warning when main.c is missing"; exit 1; }

printf 'echo Hello World\nexit\n' | ./myshell > test_echo.out
strip_prompts test_echo.out | grep -qxF 'Hello World' && echo "PASS: echo" || { echo "FAIL: echo"; exit 1; }

printf 'whoami\nuname -a\nexit\n' | ./myshell > test_info.out
grep -q . test_info.out && echo "PASS: whoami/uname" || { echo "FAIL: whoami/uname"; exit 1; }

# File operations and redirection
printf 'mkdir shell_test_tmp/sub\ncd shell_test_tmp\ntouch a.txt\necho Hello > a.txt\necho World >> a.txt\ncat a.txt\ncd ..\nrm shell_test_tmp/a.txt\nrmdir shell_test_tmp/sub\nrmdir shell_test_tmp\nexit\n' | ./myshell > test_files.out
grep -q 'Hello' test_files.out && grep -q 'World' test_files.out && echo "PASS: file operations/redirection" || { echo "FAIL: file operations/redirection"; exit 1; }

# Input redirection and pipe
printf 'echo one > pipe_input.txt\ncat < pipe_input.txt | wc -l\nrm pipe_input.txt\nexit\n' | ./myshell > test_pipe.out
grep -q ' 1$' test_pipe.out && echo "PASS: pipe and input redirection" || { echo "FAIL: pipe and input redirection"; exit 1; }

# Operators work without spaces around them
printf 'echo Hello>nospace.txt\necho World>>nospace.txt\ncat<nospace.txt|wc -l\nrm nospace.txt\nsleep 1&\nexit\n' | ./myshell > test_nospace.out 2>&1
strip_prompts test_nospace.out | grep -qx '2' && grep -q '\[background pid' test_nospace.out && [ ! -e nospace.txt ] && echo "PASS: operators without spaces" || { echo "FAIL: operators without spaces"; exit 1; }

# Unknown commands are reported clearly
printf 'nosuchcommand\nexit\n' | ./myshell > test_notfound.out 2>&1
grep -qF 'myshell: nosuchcommand: command not found' test_notfound.out && echo "PASS: command not found" || { echo "FAIL: command not found"; exit 1; }

# History
printf 'pwd\necho test\nhistory\nexit\n' | ./myshell > test_history.out
grep -q '1  pwd' test_history.out && grep -q '2  echo test' test_history.out && echo "PASS: history" || { echo "FAIL: history"; exit 1; }

# history -c clears the list in the shell itself, so only later commands remain
printf 'pwd\necho test\nhistory -c\nhistory\nexit\n' | ./myshell > test_history_clear.out
strip_prompts test_history_clear.out | grep -qx '1  history' && ! grep -q '  pwd' test_history_clear.out && echo "PASS: history -c" || { echo "FAIL: history -c"; exit 1; }

# Background execution
printf 'sleep 1 &\necho background\nexit\n' | ./myshell > test_bg.out
grep -q 'background' test_bg.out && grep -q '\[background pid' test_bg.out && echo "PASS: background execution" || { echo "FAIL: background execution"; exit 1; }

# cd never leaves the root: "..", "/", "~" and no argument all stop at the root
mkdir -p shell_test_tmp/cdcheck
printf 'cd shell_test_tmp/cdcheck\npwd\ncd ../..\npwd\ncd ..\npwd\ncd /shell_test_tmp\npwd\ncd\npwd\ncd ~/shell_test_tmp/cdcheck\npwd\ncd /tmp\nexit\n' | ./myshell > test_cd.out 2>&1
expected=$(printf '%s\n' "/shell_test_tmp/cdcheck" "/" "/" "/shell_test_tmp" "/" "/shell_test_tmp/cdcheck")
actual=$(strip_prompts test_cd.out | grep '^/')
[ "$actual" = "$expected" ] && grep -qF 'cd: /tmp: No such file or directory' test_cd.out && echo "PASS: cd stays inside shell root" || { echo "FAIL: cd stays inside shell root"; exit 1; }

# File commands and redirections use the same root
printf 'echo inside > /shell_test_tmp/j.txt\ncd shell_test_tmp/cdcheck\ncat /shell_test_tmp/j.txt\nls ../../../..\nexit\n' | ./myshell > test_paths.out 2>&1
[ -f shell_test_tmp/j.txt ] && strip_prompts test_paths.out | grep -qxF 'inside' && grep -q 'main\.c' test_paths.out && echo "PASS: paths resolve inside shell root" || { echo "FAIL: paths resolve inside shell root"; exit 1; }
rm -rf shell_test_tmp

rm -f test_*.out

echo "All automated tests passed."
