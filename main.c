/*
 * MAYESHA'S SHELL - a small UNIX-like shell built with POSIX system calls
 *
 * HOW IT WORKS: main() repeats   READ -> SPLIT -> DECIDE -> RUN   in a loop.
 *
 *  STEP 1  Start-up        find_shell_root(): the folder containing main.c
 *                          becomes "/" for the user.
 *  STEP 2  Read            Show the prompt, read one line with getline().
 *  STEP 3  History         add_history() saves the line.
 *  STEP 4  Tokenize        tokenize_command() splits the line into words and
 *                          the operators  |  <  >  >>  &
 *  STEP 5  Background?     A "&" at the end means: do not wait for it.
 *  STEP 6  Pipe?           "cmd1 | cmd2" -> execute_pipe()
 *                          (pipe() + two fork() + dup2()).
 *  STEP 7  Redirections    parse_segment() takes out < > >> and their file
 *                          names, leaving argv = command + arguments.
 *  STEP 8  Built-ins       cd, echo, help, exit, history run inside the shell
 *                          itself (no fork), because cd, exit and history -c
 *                          must change the shell.
 *  STEP 9  Other commands  execute_external(): fork() a child. The child sets up
 *                          redirections (open + dup2), then runs our own C
 *                          function (ls, cat, cp, ...) or execvp() for a real
 *                          program (wc, grep, sleep, ...). The parent waits with
 *                          waitpid(), unless the command ended with "&".
 *  STEP 10 Exit            "exit" or Ctrl+D: free memory, return the exit status.
 *
 * Paths: resolve_path() turns every path the user types into a real path inside
 * the shell root ("/" and "~" mean the root, ".." cannot go above it).
 */

/* Turns on the full set of POSIX/GNU functions (getline, realpath, setenv, ...). */
#define _GNU_SOURCE

/* Header files: each one gives us a group of library functions. */
#include <stdio.h>        /* printf, fprintf, getline, fopen, fgets */
#include <stdlib.h>       /* free, getenv, setenv, strtol, realpath, exit */
#include <string.h>       /* strcmp, strcpy, strlen, strdup, strtok_r, strerror */
#include <unistd.h>       /* fork, execvp, read, write, close, chdir, getcwd, dup2, pipe */
#include <fcntl.h>        /* open() and its flags O_RDONLY, O_CREAT, ... */
#include <errno.h>        /* errno: the error number of the last failed call */
#include <pwd.h>          /* getpwuid() for whoami */
#include <sys/types.h>    /* types such as pid_t, mode_t, uid_t */
#include <sys/stat.h>     /* stat(), mkdir(), utimensat(), permission bits */
#include <sys/wait.h>     /* waitpid() and WIFEXITED / WEXITSTATUS */
#include <dirent.h>       /* opendir(), readdir(), closedir() for ls */
#include <sys/utsname.h>  /* uname() */
#include <time.h>         /* time types used by utimensat() */
#include <limits.h>       /* PATH_MAX: the longest allowed path */
#include <ctype.h>        /* isspace() */

#define MAX_ARGS 128      /* most words allowed in one command line */
#define BUFFER_SIZE 4096  /* block size for read() and write() */
#define MAX_HISTORY 100   /* commands kept by "history" */

/* Global state of the shell */
static char *history[MAX_HISTORY];   /* saved command lines (STEP 3) */
static int history_count = 0;        /* how many lines are saved in history[] */
static char shell_root[PATH_MAX];    /* real path of the folder shown as "/" */

/* =========================================================================
 * SECTION 1: Help menu and command history
 * ========================================================================= */

/* help: print the list of commands. Runs in the shell process (STEP 8). */
static void print_help(void)
{
    /* Title of the help menu. */
    printf("\n========== MAYESHA'S SHELL HELP ==========\n");
    /* Explain what "/" means in this shell. */
    printf("Paths: '/' and '~' mean the shell root (the folder containing main.c).\n\n");
    /* Group 1: commands that look at files and folders. */
    printf("Standard file/directory commands:\n");
    printf("  pwd                     Print current working directory\n");
    printf("  ls [options] [dir]      List directory contents\n");
    printf("  cd [dir]                Change directory; no dir goes to / (builtin)\n");
    printf("  whoami                  Display current user\n");
    printf("  uname [-a]              Display system information\n");
    /* Group 2: commands that create, remove, copy or move files. */
    printf("\nFile/directory manipulation:\n");
    printf("  mkdir <dir> [mode]      Create directory (default mode 0755)\n");
    printf("  touch <file>...         Create/update file timestamp\n");
    printf("  rm <file/dir>...        Remove file or empty directory\n");
    printf("  cp <source> <dest>      Copy a file\n");
    printf("  mv <source> <dest>      Move/rename file or directory\n");
    /* Group 3: commands that show file contents or system information. */
    printf("\nFile/process inspection:\n");
    printf("  cat <file>...            Display file contents\n");
    printf("  echo <text>...           Print text or environment variables\n");
    printf("  uptime                   Show uptime and load averages\n");
    printf("  meminfo                  Show memory statistics\n");
    /* Group 4: commands that control the shell itself. */
    printf("\nShell commands:\n");
    printf("  help                     Show this help menu\n");
    printf("  history [-c]             Show command history (-c clears it)\n");
    printf("  clear                    Clear terminal\n");
    printf("  exit [status]             Exit shell\n");
    /* Group 5: pipes, redirection, background jobs and history. */
    printf("\nAdvanced features:\n");
    printf("  cmd1 | cmd2              Pipe stdout of cmd1 to stdin of cmd2\n");
    printf("  cmd > file               Redirect stdout (overwrite)\n");
    printf("  cmd >> file              Redirect stdout (append)\n");
    printf("  cmd < file               Redirect stdin from file\n");
    printf("  cmd &                    Run external command in background\n");
    printf("  history                  In-memory command history (up to 100)\n");
    /* Some example command lines. */
    printf("\nExamples:\n");
    printf("  ls -l | wc -l\n");
    printf("  ls > files.txt\n");
    printf("  cat < input.txt\n");
    printf("  echo hello >> log.txt\n");
    printf("  sleep 10 &\n");
    /* Bottom line of the menu. */
    printf("===================================\n\n");
}

/* STEP 3: save a copy of the command line. When 100 are stored, the oldest is dropped. */
static void add_history(const char *command)
{
    /* Nothing to save if the line is missing or empty. */
    if (command == NULL || command[0] == '\0')
        return;

    /* The history is full (100 lines): make room by removing the oldest line. */
    if (history_count == MAX_HISTORY)
    {
        /* Free the memory of the oldest line (position 0). */
        free(history[0]);
        /* Move every other line one place to the left. */
        for (int i = 1; i < MAX_HISTORY; i++)
            history[i - 1] = history[i];
        /* One line fewer is stored now. */
        history_count--;
    }

    /* strdup() makes our own copy of the line (the original buffer gets reused). */
    history[history_count] = strdup(command);
    /* If the copy worked, count it. */
    if (history[history_count] != NULL)
        history_count++;
}

/* history: print the saved commands, numbered from 1. */
static void print_history(void)
{
    /* Print every saved line with its number (counting from 1, not 0). */
    for (int i = 0; i < history_count; i++)
        printf("%d  %s\n", i + 1, history[i]);
}

/* Free the memory used by the history: for "history -c", and at exit (STEP 10). */
static void clear_history(void)
{
    /* Free the memory of every saved line. */
    for (int i = 0; i < history_count; i++)
        free(history[i]);
    /* The list is now empty. */
    history_count = 0;
}

/* history [-c]: print the saved commands, or clear them with -c.
   Runs in the shell process (STEP 8): a child process has only a copy of
   the history, so clearing it there would not change the shell's list. */
static int cmd_history(int argc, char **argv)
{
    /* "history" with no options: show the list. */
    if (argc == 1)
    {
        /* Print the saved commands. */
        print_history();
        /* Return 0 (success). */
        return 0;
    }

    /* "history -c": clear the list. */
    if (argc == 2 && strcmp(argv[1], "-c") == 0)
    {
        /* Free all saved lines. */
        clear_history();
        /* Return 0 (success). */
        return 0;
    }

    /* Anything else is a mistake: show the correct usage. */
    fprintf(stderr, "Usage: history [-c]\n");
    /* Return 1 (failure). */
    return 1;
}

/* =========================================================================
 * SECTION 2: Small helpers
 * ========================================================================= */

/* Print an error such as "cat: a.txt: No such file or directory".
   strerror(errno) turns the error number of the last failed system call into text. */
static void print_errno(const char *command, const char *path)
{
    /* If we know which file caused the error, show the command, the file and the reason. */
    if (path != NULL)
        fprintf(stderr, "%s: %s: %s\n", command, path, strerror(errno));
    /* Otherwise show only the command and the reason. */
    else
        fprintf(stderr, "%s: %s\n", command, strerror(errno));
}

/* Turn text like "755" into a permission mode for mkdir (base 8). */
static int parse_octal_mode(const char *text, mode_t *mode)
{
    /* end will point to the first character strtol() could not read. */
    char *end;
    /* The number read from the text. */
    long value;

    /* Missing or empty text is not a valid mode. */
    if (text == NULL || text[0] == '\0')
        return -1;

    /* Reset errno, so we can tell whether strtol() reports an error. */
    errno = 0;
    /* Read the text as a base-8 (octal) number, e.g. "755" -> 0755. */
    value = strtol(text, &end, 8);

    /* Reject: strtol() failed, extra characters follow (e.g. "75x"), or out of range. */
    if (errno != 0 || *end != '\0' || value < 0 || value > 07777)
        return -1;

    /* Give the result to the caller. */
    *mode = (mode_t)value;
    /* Return 0 (success). */
    return 0;
}

/* =========================================================================
 * SECTION 3: Shell root - the folder with main.c is "/" for the user
 * ========================================================================= */

/* Look for main.c in dir, then in each folder above it.
   If found, that folder is copied into shell_root and 0 is returned.
   Example: dir = /home/u/62_SH_01/docs  ->  checks .../docs/main.c,
            then /home/u/62_SH_01/main.c (found), so the root is /home/u/62_SH_01 */
static int find_main_c_upwards(const char *dir)
{
    /* The folder we are checking right now. */
    char current[PATH_MAX];
    /* Start with the folder we were given. */
    strcpy(current, dir);

    /* Stop at "/": the whole file system cannot be the shell root. */
    while (strcmp(current, "/") != 0)
    {
        /* Space for the full path "<folder>/main.c". */
        char candidate[PATH_MAX];
        /* stat() will fill this with information about that file. */
        struct stat st;
        /* Build the path "<folder>/main.c". */
        int n = snprintf(candidate, sizeof(candidate), "%s/main.c", current);

        /* The path fit, the file exists, and it is a normal file: main.c is found. */
        if (n < (int)sizeof(candidate) && stat(candidate, &st) == 0 && S_ISREG(st.st_mode))
        {
            /* This folder becomes the shell root. */
            strcpy(shell_root, current);
            /* Return 0 (found). */
            return 0;
        }

        /* Go up one folder: find the last '/' in the path. */
        char *slash = strrchr(current, '/');
        /* No '/' left, or the next folder up would be "/": stop searching. */
        if (slash == NULL || slash == current)
            break;   /* the next folder up would be "/" */
        /* Cut the path at that '/', e.g. /a/b/c becomes /a/b. */
        *slash = '\0';
    }

    /* main.c was not found in this folder or in any folder above it. */
    return -1;
}

/* STEP 1: the shell root is the folder that contains main.c.
   We look for main.c in two places, each time also checking the folders above:
     1. the folder of the myshell program - readlink("/proc/self/exe") gives
        the program's full path, and cutting at the last '/' removes "myshell";
     2. the folder the shell was started from - getcwd().
   If main.c is not found at all, the folder of myshell is used, with a warning. */
static int find_shell_root(void)
{
    /* Will hold the folder of the myshell program ("" means unknown). */
    char exe_dir[PATH_MAX] = "";
    /* /proc/self/exe is a link to the running program; readlink() reads its full path. */
    ssize_t n = readlink("/proc/self/exe", exe_dir, sizeof(exe_dir) - 1);
    /* n > 0 means readlink() worked and wrote n characters. */
    if (n > 0)
    {
        /* readlink() does not end the text, so add the end marker '\0'. */
        exe_dir[n] = '\0';
        /* Find the last '/', e.g. in /home/u/62_SH_01/myshell. */
        char *slash = strrchr(exe_dir, '/');
        /* Cut the path there: this removes "myshell" and leaves the folder. */
        if (slash != NULL && slash != exe_dir)
            *slash = '\0';
        /* The program is directly in "/": treat its folder as unknown. */
        else
            exe_dir[0] = '\0';
    }

    /* Will hold the folder the shell was started from ("" means unknown). */
    char start_dir[PATH_MAX] = "";
    /* getcwd() gives the current folder; if it fails, mark it as unknown. */
    if (getcwd(start_dir, sizeof(start_dir)) == NULL)
        start_dir[0] = '\0';

    /* Search for main.c from the program's folder first, then from the start folder. */
    if ((exe_dir[0] != '\0' && find_main_c_upwards(exe_dir) == 0) ||
        (start_dir[0] != '\0' && find_main_c_upwards(start_dir) == 0))
        return 0;

    /* No main.c anywhere. If the program's folder is unknown too, give up. */
    if (exe_dir[0] == '\0')
        return -1;
    /* Otherwise warn the user... */
    fprintf(stderr, "myshell: main.c not found, using the folder of myshell as the root\n");
    /* ...and use the folder of myshell as the root. */
    strcpy(shell_root, exe_dir);
    /* Return 0 (a root was chosen). */
    return 0;
}

/* True if a real path is the root itself or somewhere inside it. */
static int path_is_inside_root(const char *path)
{
    /* Length of the root path. */
    size_t root_len = strlen(shell_root);
    /* Inside means: exactly the root, OR it starts with the root followed by '/'.
       (The '/' check stops "/home/u/62_SH_01_old" from counting as inside.) */
    return strcmp(path, shell_root) == 0 ||
           (strncmp(path, shell_root, root_len) == 0 && path[root_len] == '/');
}

/* Current directory as the user sees it, used by pwd and the prompt.
   getcwd() gives the real path; we cut off the root part, so
   /home/u/62_SH_01/docs is shown as /docs. */
static int get_virtual_path(char *out, size_t size)
{
    /* Space for the real current folder. */
    char cwd[PATH_MAX];

    /* getcwd() gives the real current folder, e.g. /home/u/62_SH_01/docs. */
    if (getcwd(cwd, sizeof(cwd)) == NULL)
        return -1;

    /* Length of the root path. */
    size_t root_len = strlen(shell_root);
    /* At the root itself, the user sees "/". */
    const char *inside = "/";

    /* Below the root, the user sees the part after the root, e.g. "/docs". */
    if (strncmp(cwd, shell_root, root_len) == 0 && cwd[root_len] == '/')
        inside = cwd + root_len;

    /* The result must fit in the caller's buffer. */
    if (strlen(inside) + 1 > size)
        return -1;
    /* Copy the result for the caller. */
    strcpy(out, inside);
    /* Return 0 (success). */
    return 0;
}

/* Translate a path typed by the user into a real path inside the shell root.
   "/" and "~" mean the root, and ".." never climbs above it.
   Example (root = /home/u/62_SH_01, user is in /docs):
       "a.txt"     -> /home/u/62_SH_01/docs/a.txt
       "/b.txt"    -> /home/u/62_SH_01/b.txt
       "../../.."  -> /home/u/62_SH_01            (stops at the root)
   Every command calls this before its system call. */
static int resolve_path(const char *input, char *out, size_t size)
{
    /* The path as the user sees it, built step by step, e.g. "/docs/a.txt". */
    char virtual_path[PATH_MAX];
    /* The part of the input that is still to be handled. */
    const char *rest = input;

    /* Starts with '/': start from the root "/". */
    if (input[0] == '/')
        strcpy(virtual_path, "/");
    /* Is "~" or starts with "~/": also start from the root. */
    else if (input[0] == '~' && (input[1] == '\0' || input[1] == '/'))
    {
        /* Start from the root. */
        strcpy(virtual_path, "/");
        /* Skip the '~' character. */
        rest = input + 1;
    }
    /* A relative path: start from the current folder (if that fails, give up). */
    else if (get_virtual_path(virtual_path, sizeof(virtual_path)) < 0)
        return -1;

    /* A copy of the rest of the path, because strtok_r() changes the text it splits. */
    char components[PATH_MAX];
    /* Too long to copy: fail with the error "File name too long". */
    if (strlen(rest) >= sizeof(components))
    {
        /* Set the error number that print_errno() will show. */
        errno = ENAMETOOLONG;
        /* Return -1 (failure). */
        return -1;
    }
    /* Make the copy. */
    strcpy(components, rest);

    /* Current length of virtual_path. */
    size_t len = strlen(virtual_path);
    /* strtok_r() uses this to remember where it stopped. */
    char *saveptr;
    /* Split the path at every '/' and handle one part (a folder or file name) at a time. */
    for (char *part = strtok_r(components, "/", &saveptr); part != NULL;
         part = strtok_r(NULL, "/", &saveptr))
    {
        /* "." means "this folder": nothing to do. */
        if (strcmp(part, ".") == 0)
            continue;

        /* ".." means "one folder up". */
        if (strcmp(part, "..") == 0)
        {
            /* Move back over the last name, e.g. "/docs/notes" -> "/docs/". */
            while (len > 1 && virtual_path[len - 1] != '/')
                len--;
            /* Also remove the '/' before it, unless back at "/" (so ".." stops at the root). */
            if (len > 1)
                len--;
            /* End the string at the new length. */
            virtual_path[len] = '\0';
            /* Go on with the next part. */
            continue;
        }

        /* A normal name: it will be added as "/name". Get its length. */
        size_t part_len = strlen(part);
        /* The result would be too long: fail with "File name too long". */
        if (len + 1 + part_len >= sizeof(virtual_path))
        {
            /* Set the error number that print_errno() will show. */
            errno = ENAMETOOLONG;
            /* Return -1 (failure). */
            return -1;
        }
        /* Add a '/' first, unless the path is just "/". */
        if (len > 1)
            virtual_path[len++] = '/';
        /* Add the name. */
        strcpy(virtual_path + len, part);
        /* Update the length. */
        len += part_len;
    }

    /* For "/" add nothing after the root; otherwise add the whole virtual path. */
    const char *suffix = (strcmp(virtual_path, "/") == 0) ? "" : virtual_path;
    /* Real path = root + virtual path, e.g. /home/u/62_SH_01 + /docs/a.txt. */
    if (snprintf(out, size, "%s%s", shell_root, suffix) >= (int)size)
    {
        /* It did not fit in the caller's buffer: "File name too long". */
        errno = ENAMETOOLONG;
        /* Return -1 (failure). */
        return -1;
    }
    /* Return 0 (success). */
    return 0;
}

/* open() for a path typed by the user, resolved inside the shell root. */
static int open_in_root(const char *path, int flags, mode_t mode)
{
    /* Space for the real path. */
    char real[PATH_MAX];
    /* Turn the user's path into a real path inside the root (stop if that fails). */
    if (resolve_path(path, real, sizeof(real)) < 0)
        return -1;
    /* Open the real path and return its file descriptor (a small number, or -1). */
    return open(real, flags, mode);
}

/* Keep $PWD equal to what pwd prints. */
static void update_pwd_env(void)
{
    /* Space for the folder the user sees. */
    char virtual_path[PATH_MAX];
    /* Get it, and if that worked, store it in the environment variable PWD. */
    if (get_virtual_path(virtual_path, sizeof(virtual_path)) == 0)
        setenv("PWD", virtual_path, 1);
}

/* =========================================================================
 * SECTION 4: File & directory inspection - cd, pwd, ls, whoami, uname
 * ========================================================================= */

/* cd [dir]: change the shell's own directory with chdir().
   It must run in the shell process (STEP 8): if a child process changed
   directory, the change would be lost when the child exits. */
static int cmd_cd(int argc, char **argv)
{
    /* cd takes at most one folder name: more is an error, return 1 (failure). */
    if (argc > 2)
    {
        fprintf(stderr, "cd: too many arguments\n");
        return 1;
    }

    /* No argument goes to the shell root. */
    const char *path = (argc == 2) ? argv[1] : "/";

    /* The path inside the root, as built by resolve_path(). */
    char target[PATH_MAX];
    /* The same path with every symbolic link followed. */
    char real_target[PATH_MAX];
    /* Translate the path; realpath() also checks that it exists. If not, print why and fail. */
    if (resolve_path(path, target, sizeof(target)) < 0 ||
        realpath(target, real_target) == NULL)
    {
        print_errno("cd", path);
        return 1;
    }

    /* A symbolic link could lead outside the root: refuse and fail. */
    if (!path_is_inside_root(real_target))
    {
        fprintf(stderr, "cd: %s: outside the shell root\n", path);
        return 1;
    }

    /* chdir() changes the shell's current folder. If it fails (e.g. not a folder), print why. */
    if (chdir(real_target) < 0)
    {
        print_errno("cd", path);
        return 1;
    }

    /* Keep $PWD the same as what pwd prints. */
    update_pwd_env();
    /* Return 0 (success). */
    return 0;
}

/* pwd: print the current directory - getcwd(), shown relative to the root. */
static int cmd_pwd(int argc, char **argv)
{
    /* pwd does not use argv; this line only stops an "unused variable" warning. */
    (void)argv;

    /* pwd takes no arguments: anything extra is an error, return 1 (failure). */
    if (argc != 1)
    {
        fprintf(stderr, "pwd: too many arguments\n");
        return 1;
    }

    /* Space for the folder the user sees. */
    char virtual_path[PATH_MAX];
    /* Get the current folder as the user sees it, e.g. "/docs". If it fails, print why. */
    if (get_virtual_path(virtual_path, sizeof(virtual_path)) < 0)
    {
        perror("pwd");
        return 1;
    }

    /* Print it. */
    printf("%s\n", virtual_path);
    /* Return 0 (success). */
    return 0;
}

/* Build the "drwxr-xr-x" text for ls -l from the mode bits given by stat(). */
static void print_permissions(mode_t mode)
{
    /* Start with "no permissions": 10 dashes (plus the end marker = 11 characters). */
    char permissions[11] = "----------";

    /* Position 0: 'd' for a directory, 'l' for a symbolic link. */
    if (S_ISDIR(mode)) permissions[0] = 'd';
    if (S_ISLNK(mode)) permissions[0] = 'l';
    /* Positions 1-3: can the OWNER read / write / execute? */
    if (mode & S_IRUSR) permissions[1] = 'r';
    if (mode & S_IWUSR) permissions[2] = 'w';
    if (mode & S_IXUSR) permissions[3] = 'x';
    /* Positions 4-6: can the GROUP read / write / execute? */
    if (mode & S_IRGRP) permissions[4] = 'r';
    if (mode & S_IWGRP) permissions[5] = 'w';
    if (mode & S_IXGRP) permissions[6] = 'x';
    /* Positions 7-9: can OTHERS read / write / execute? */
    if (mode & S_IROTH) permissions[7] = 'r';
    if (mode & S_IWOTH) permissions[8] = 'w';
    if (mode & S_IXOTH) permissions[9] = 'x';

    /* Print the result, e.g. "drwxr-xr-x". */
    printf("%s", permissions);
}

/* List one directory: opendir() -> readdir() for each entry -> closedir().
   With -l, stat() each entry to get its permissions, link count and size. */
static int list_directory(const char *real_path, const char *shown_path, int long_format)
{
    /* opendir() opens the folder so we can read its list of entries. */
    DIR *dir = opendir(real_path);
    /* It failed (e.g. no such folder, or no permission): print why and fail. */
    if (dir == NULL)
    {
        print_errno("ls", shown_path);
        return 1;
    }

    /* One entry (one file or folder name) from the list. */
    struct dirent *entry;
    /* Becomes 1 if anything goes wrong. */
    int status = 0;

    /* readdir() gives the next entry each time; NULL means the list is finished. */
    while ((entry = readdir(dir)) != NULL)
    {
        /* Skip hidden entries, including "." and "..". */
        if (entry->d_name[0] == '.')
            continue;

        /* Plain ls (no -l): print just the name, then go to the next entry. */
        if (!long_format)
        {
            printf("%s  ", entry->d_name);
            continue;
        }

        /* ls -l needs the full path of the entry to call stat(). */
        char fullpath[BUFFER_SIZE * 2];
        /* Build "<folder>/<name>". */
        int n = snprintf(fullpath, sizeof(fullpath), "%s/%s", real_path, entry->d_name);
        /* The path did not fit: report it, remember the failure, skip this entry. */
        if (n < 0 || (size_t)n >= sizeof(fullpath))
        {
            fprintf(stderr, "ls: path too long: %s\n", entry->d_name);
            status = 1;
            continue;
        }

        /* stat() will fill this with the entry's type, permissions, size, ... */
        struct stat st;
        /* Call stat(); if it fails, report it, remember the failure, skip this entry. */
        if (stat(fullpath, &st) < 0)
        {
            print_errno("ls", entry->d_name);
            status = 1;
            continue;
        }

        /* Print the permissions, e.g. "-rw-r--r--". */
        print_permissions(st.st_mode);
        /* Then the link count, the size in bytes and the name. */
        printf(" %5lu %8ld %s\n",
               (unsigned long)st.st_nlink,
               (long)st.st_size,
               entry->d_name);
    }

    /* Plain ls printed all names on one line: end that line. */
    if (!long_format)
        printf("\n");

    /* closedir() closes the folder; if it fails, print why and remember the failure. */
    if (closedir(dir) < 0)
    {
        perror("ls: closedir");
        status = 1;
    }

    /* Return 0 if everything worked, 1 if anything failed. */
    return status;
}

/* ls [-l] [path]: stat() the path; a directory is listed, a file is just printed. */
static int cmd_ls(int argc, char **argv)
{
    /* Becomes 1 if the user typed -l. */
    int long_format = 0;
    /* The path to list: "." (the current folder) unless the user gives one. */
    const char *path = ".";

    /* Look at every argument after "ls". */
    for (int i = 1; i < argc; i++)
    {
        /* "-l" turns on the long format. */
        if (strcmp(argv[i], "-l") == 0)
            long_format = 1;
        /* Any other option starting with '-' is not supported: error, return 1. */
        else if (argv[i][0] == '-')
        {
            fprintf(stderr, "ls: unsupported option: %s\n", argv[i]);
            return 1;
        }
        /* Anything else is the path to list. */
        else
        {
            /* Only one path is allowed: a second one is an error. */
            if (path != NULL && strcmp(path, ".") != 0)
            {
                fprintf(stderr, "ls: multiple paths are not supported\n");
                return 1;
            }
            /* Remember the path. */
            path = argv[i];
        }
    }

    /* The real path inside the root. */
    char real[PATH_MAX];
    /* stat() will fill this with information about the path. */
    struct stat st;
    /* Translate the path and stat() it; if either fails, print why and fail. */
    if (resolve_path(path, real, sizeof(real)) < 0 || stat(real, &st) < 0)
    {
        print_errno("ls", path);
        return 1;
    }

    /* The path is a file, not a folder: print only that file. */
    if (!S_ISDIR(st.st_mode))
    {
        /* ls -l file: permissions, then link count, size and name. */
        if (long_format)
        {
            print_permissions(st.st_mode);
            printf(" %5lu %8ld %s\n",
                   (unsigned long)st.st_nlink,
                   (long)st.st_size,
                   path);
        }
        /* ls file: just the name. */
        else
            printf("%s\n", path);
        /* Return 0 (success). */
        return 0;
    }

    /* The path is a folder: list everything inside it. */
    return list_directory(real, path, long_format);
}

/* whoami: getuid() gives the user ID number; getpwuid() looks up its name. */
static int cmd_whoami(int argc, char **argv)
{
    /* whoami does not use argv; this line only stops an "unused variable" warning. */
    (void)argv;

    /* whoami takes no arguments: anything extra is an error, return 1. */
    if (argc != 1)
    {
        fprintf(stderr, "whoami: no arguments expected\n");
        return 1;
    }

    /* getuid() returns the user ID number of whoever runs the shell, e.g. 1000. */
    uid_t uid = getuid();
    /* getpwuid() looks that number up in the user database (/etc/passwd). */
    struct passwd *pw = getpwuid(uid);

    /* No user has that number: print an error and fail. */
    if (pw == NULL)
    {
        fprintf(stderr, "whoami: cannot determine username for UID %u\n",
                (unsigned)uid);
        return 1;
    }

    /* Print the user name, e.g. "mayesha". */
    printf("%s\n", pw->pw_name);
    /* Return 0 (success). */
    return 0;
}

/* uname [-a]: the uname() system call fills a struct with the OS name,
   host name, kernel release/version and machine type (e.g. x86_64). */
static int cmd_uname(int argc, char **argv)
{
    /* Becomes 1 if the user typed -a. */
    int all = 0;

    /* Look at every argument after "uname". */
    for (int i = 1; i < argc; i++)
    {
        /* "-a" means: show all the details. */
        if (strcmp(argv[i], "-a") == 0)
            all = 1;
        /* Any other option is not supported: error, return 1. */
        else
        {
            fprintf(stderr, "uname: unsupported option: %s\n", argv[i]);
            return 1;
        }
    }

    /* The uname() system call fills this struct with the system details. */
    struct utsname info;
    /* Call uname(); if it fails, print why and fail. */
    if (uname(&info) < 0)
    {
        perror("uname");
        return 1;
    }

    /* uname -a: OS name, host name, kernel release, kernel version, machine type. */
    if (all)
    {
        printf("%s %s %s %s %s\n",
               info.sysname, info.nodename, info.release,
               info.version, info.machine);
    }
    /* Plain uname: only the OS name, e.g. "Linux". */
    else
    {
        printf("%s\n", info.sysname);
    }

    /* Return 0 (success). */
    return 0;
}

/* =========================================================================
 * SECTION 5: File & directory manipulation - mkdir, touch, rm, cp, mv
 * ========================================================================= */

/* mkdir <dir> [mode]: mkdir() system call. The mode defaults to 755. */
static int cmd_mkdir(int argc, char **argv)
{
    /* mkdir needs a folder name and may have a mode (2 or 3 words): otherwise show usage. */
    if (argc < 2 || argc > 3)
    {
        fprintf(stderr, "Usage: mkdir <directory> [mode]\n");
        return 1;
    }

    /* Default permissions: rwxr-xr-x. */
    mode_t mode = 0755;
    /* If a mode was given (e.g. 700), read it; if it is not valid octal, error. */
    if (argc == 3 && parse_octal_mode(argv[2], &mode) != 0)
    {
        fprintf(stderr, "mkdir: invalid mode '%s' (use octal, e.g. 755)\n", argv[2]);
        return 1;
    }

    /* The real path inside the root. */
    char real[PATH_MAX];
    /* Translate the name, then create the folder with mkdir(); if either fails, print why. */
    if (resolve_path(argv[1], real, sizeof(real)) < 0 || mkdir(real, mode) < 0)
    {
        print_errno("mkdir", argv[1]);
        return 1;
    }

    /* Return 0 (success). */
    return 0;
}

/* touch <file>...: open() with O_CREAT creates the file if it is missing,
   then utimensat() sets its access/modification time to now. */
static int cmd_touch(int argc, char **argv)
{
    /* touch needs at least one file name: otherwise show usage. */
    if (argc < 2)
    {
        fprintf(stderr, "Usage: touch <file>...\n");
        return 1;
    }

    /* Becomes 1 if any file fails. */
    int status = 0;

    /* Handle every file name that was given. */
    for (int i = 1; i < argc; i++)
    {
        /* The real path inside the root. */
        char real[PATH_MAX];
        /* File descriptor; -1 means "not opened". */
        int fd = -1;
        /* Translate the name, then open it; O_CREAT creates the file if it does not exist. */
        if (resolve_path(argv[i], real, sizeof(real)) == 0)
            fd = open(real, O_WRONLY | O_CREAT, 0666);
        /* Could not open or create it: print why, remember the failure, go to the next file. */
        if (fd < 0)
        {
            print_errno("touch", argv[i]);
            status = 1;
            continue;
        }

        /* We only needed to create the file, so close it again (report it if that fails). */
        if (close(fd) < 0)
        {
            print_errno("touch", argv[i]);
            status = 1;
            continue;
        }

        /* utimensat() with NULL sets the access and modification time to now. */
        if (utimensat(AT_FDCWD, real, NULL, 0) < 0)
        {
            print_errno("touch", argv[i]);
            status = 1;
        }
    }

    /* Return 0 if every file worked, 1 if any failed. */
    return status;
}

/* rm <path>...: stat() tells file or directory; unlink() removes a file,
   rmdir() removes an empty directory. */
static int cmd_rm(int argc, char **argv)
{
    /* rm needs at least one name: otherwise show usage. */
    if (argc < 2)
    {
        fprintf(stderr, "Usage: rm <file-or-empty-directory>...\n");
        return 1;
    }

    /* Becomes 1 if anything fails. */
    int status = 0;

    /* Handle every name that was given. */
    for (int i = 1; i < argc; i++)
    {
        /* The real path inside the root. */
        char real[PATH_MAX];
        /* stat() will fill this: is it a file or a folder? */
        struct stat st;
        /* Translate the name and stat() it; if it does not exist, print why and skip it. */
        if (resolve_path(argv[i], real, sizeof(real)) < 0 || stat(real, &st) < 0)
        {
            print_errno("rm", argv[i]);
            status = 1;
            continue;
        }

        /* Result of the remove call: 0 = worked, -1 = failed. */
        int result;
        /* A folder is removed with rmdir() (it must be empty)... */
        if (S_ISDIR(st.st_mode))
            result = rmdir(real);
        /* ...a file is removed with unlink(). */
        else
            result = unlink(real);

        /* Removing failed (e.g. folder not empty): print why and remember the failure. */
        if (result < 0)
        {
            print_errno("rm", argv[i]);
            status = 1;
        }
    }

    /* Return 0 if everything was removed, 1 if anything failed. */
    return status;
}

/* Copy loop: read() a block from the source, write() it to the destination,
   until read() returns 0 (end of file). write() may write less than asked,
   so the inner loop keeps writing until the whole block is out. */
static int copy_file(const char *source, const char *destination)
{
    /* Open the source file for reading. */
    int src = open_in_root(source, O_RDONLY, 0);
    /* Could not open it: print why and fail. */
    if (src < 0)
    {
        print_errno("cp", source);
        return 1;
    }

    /* fstat() will fill this with information about the open source file. */
    struct stat st;
    /* We need the source's permissions; if fstat() fails, print why, close the source, fail. */
    if (fstat(src, &st) < 0)
    {
        print_errno("cp", source);
        close(src);
        return 1;
    }

    /* Open (or create) the destination for writing, emptied first (O_TRUNC),
       with the same permissions as the source. */
    int dst = open_in_root(destination, O_WRONLY | O_CREAT | O_TRUNC,
                           st.st_mode & 0777);
    /* Could not open it: print why, close the source, fail. */
    if (dst < 0)
    {
        print_errno("cp", destination);
        close(src);
        return 1;
    }

    /* A 4096-byte block of data being copied. */
    char buffer[BUFFER_SIZE];
    /* How many bytes the last read() returned. */
    ssize_t bytes_read;
    /* Becomes 1 if anything fails. */
    int status = 0;

    /* Read a block from the source; 0 means end of file, -1 means an error. */
    while ((bytes_read = read(src, buffer, sizeof(buffer))) > 0)
    {
        /* How many bytes of this block have been written so far. */
        ssize_t total_written = 0;

        /* Keep writing until the whole block is written. */
        while (total_written < bytes_read)
        {
            /* Write the part of the block that is not written yet. */
            ssize_t bytes_written = write(dst,
                                          buffer + total_written,
                                          (size_t)(bytes_read - total_written));
            /* write() failed: print why, remember the failure, stop this loop. */
            if (bytes_written < 0)
            {
                print_errno("cp", destination);
                status = 1;
                break;
            }
            /* Count what was written. */
            total_written += bytes_written;
        }

        /* A write failed: stop copying. */
        if (status != 0)
            break;
    }

    /* read() returned -1: reading the source failed. Print why. */
    if (bytes_read < 0)
    {
        print_errno("cp", source);
        status = 1;
    }

    /* Close the source file (report it if that fails). */
    if (close(src) < 0)
    {
        print_errno("cp", source);
        status = 1;
    }

    /* Close the destination file (report it if that fails). */
    if (close(dst) < 0)
    {
        print_errno("cp", destination);
        status = 1;
    }

    /* Return 0 if the copy worked, 1 if anything failed. */
    return status;
}

/* cp <source> <dest>: check first (source exists, is not a directory,
   is not the same file as dest), then copy_file(). */
static int cmd_cp(int argc, char **argv)
{
    /* cp needs exactly two names, source and destination: otherwise show usage. */
    if (argc != 3)
    {
        fprintf(stderr, "Usage: cp <source> <destination>\n");
        return 1;
    }

    /* Real path of the source. */
    char real_source[PATH_MAX];
    /* Real path of the destination. */
    char real_destination[PATH_MAX];
    /* stat() will fill this with information about the source. */
    struct stat st;
    /* Translate the source and check that it exists; if not, print why and fail. */
    if (resolve_path(argv[1], real_source, sizeof(real_source)) < 0 ||
        stat(real_source, &st) < 0)
    {
        print_errno("cp", argv[1]);
        return 1;
    }

    /* Copying whole folders is not supported: error. */
    if (S_ISDIR(st.st_mode))
    {
        fprintf(stderr, "cp: directory copying is not supported: %s\n", argv[1]);
        return 1;
    }

    /* Translate the destination; if that fails, print why. */
    if (resolve_path(argv[2], real_destination, sizeof(real_destination)) < 0)
    {
        print_errno("cp", argv[2]);
        return 1;
    }

    /* Same file (e.g. "cp a.txt ./a.txt"): refuse, or O_TRUNC would empty the source. */
    if (strcmp(real_source, real_destination) == 0)
    {
        fprintf(stderr, "cp: source and destination are the same file\n");
        return 1;
    }

    /* All checks passed: do the copy. */
    return copy_file(argv[1], argv[2]);
}

/* mv <source> <dest>: rename() moves or renames in one system call. */
static int cmd_mv(int argc, char **argv)
{
    /* mv needs exactly two names: otherwise show usage. */
    if (argc != 3)
    {
        fprintf(stderr, "Usage: mv <source> <destination>\n");
        return 1;
    }

    /* Real path of the source. */
    char real_source[PATH_MAX];
    /* Real path of the destination. */
    char real_destination[PATH_MAX];
    /* Translate both names, then rename() moves/renames in one step; on failure print why. */
    if (resolve_path(argv[1], real_source, sizeof(real_source)) < 0 ||
        resolve_path(argv[2], real_destination, sizeof(real_destination)) < 0 ||
        rename(real_source, real_destination) < 0)
    {
        print_errno("mv", argv[1]);
        return 1;
    }

    /* Return 0 (success). */
    return 0;
}

/* =========================================================================
 * SECTION 6: File viewing & system info - cat, echo, uptime, meminfo
 * ========================================================================= */

/* cat [file]...: open() each file, then read() + write() it to stdout.
   With no file name it copies stdin to stdout, so "cat < a.txt" and
   "... | cat" work too. */
static int cmd_cat(int argc, char **argv)
{
    /* Becomes 1 if anything fails. */
    int status = 0;
    /* A 4096-byte block of data on its way to the screen. */
    char buffer[BUFFER_SIZE];

    /* No file names: copy stdin to stdout (used by "cat < file" and pipes). */
    if (argc == 1)
    {
        /* How many bytes the last read() returned. */
        ssize_t bytes_read;
        /* Read a block from stdin until the end of input (0) or an error (-1). */
        while ((bytes_read = read(STDIN_FILENO, buffer, sizeof(buffer))) > 0)
        {
            /* How many bytes of this block have been written so far. */
            ssize_t total_written = 0;
            /* Keep writing until the whole block is on stdout. */
            while (total_written < bytes_read)
            {
                /* Write the part of the block that is not written yet. */
                ssize_t bytes_written = write(STDOUT_FILENO,
                                              buffer + total_written,
                                              (size_t)(bytes_read - total_written));
                /* write() failed: print why and fail. */
                if (bytes_written < 0)
                {
                    perror("cat: write");
                    return 1;
                }
                /* Count what was written. */
                total_written += bytes_written;
            }
        }
        /* read() failed: print why and fail. */
        if (bytes_read < 0)
        {
            perror("cat: read");
            return 1;
        }
        /* Return 0 (success). */
        return 0;
    }

    /* With file names: print each file in turn. */
    for (int i = 1; i < argc; i++)
    {
        /* Open the file for reading (inside the shell root). */
        int fd = open_in_root(argv[i], O_RDONLY, 0);
        /* Could not open it: print why, remember the failure, go to the next file. */
        if (fd < 0)
        {
            print_errno("cat", argv[i]);
            status = 1;
            continue;
        }

        /* How many bytes the last read() returned. */
        ssize_t bytes_read;
        /* Read the file block by block until the end (0) or an error (-1). */
        while ((bytes_read = read(fd, buffer, sizeof(buffer))) > 0)
        {
            /* How many bytes of this block have been written so far. */
            ssize_t total_written = 0;

            /* Keep writing until the whole block is on stdout. */
            while (total_written < bytes_read)
            {
                /* Write the part of the block that is not written yet. */
                ssize_t bytes_written = write(STDOUT_FILENO,
                                              buffer + total_written,
                                              (size_t)(bytes_read - total_written));
                /* write() failed: print why, remember the failure, stop this loop. */
                if (bytes_written < 0)
                {
                    perror("cat: write");
                    status = 1;
                    break;
                }
                /* Count what was written. */
                total_written += bytes_written;
            }

            /* A write failed: stop reading this file. */
            if (status != 0)
                break;
        }

        /* read() failed: print why and remember the failure. */
        if (bytes_read < 0)
        {
            print_errno("cat", argv[i]);
            status = 1;
        }

        /* Close the file. */
        close(fd);
    }

    /* Return 0 if every file was printed, 1 if anything failed. */
    return status;
}

/* echo <text>...: print the words with spaces between them. A word that
   starts with $ is replaced by the environment variable from getenv(),
   e.g. echo $HOME. Runs in the shell process (STEP 8). */
static int cmd_echo(int argc, char **argv)
{
    /* Go through every word after "echo". */
    for (int i = 1; i < argc; i++)
    {
        /* Put a space between words (but not before the first one). */
        if (i > 1)
            putchar(' ');

        /* The current word. */
        const char *text = argv[i];

        /* A word like "$HOME": print the value of that environment variable. */
        if (text[0] == '$' && text[1] != '\0')
        {
            /* getenv("HOME") gives the value, e.g. "/home/mayesha" (text + 1 skips the '$'). */
            const char *value = getenv(text + 1);
            /* Print it if the variable exists (if not, print nothing). */
            if (value != NULL)
                fputs(value, stdout);
        }
        /* A normal word: print it as it is. */
        else
        {
            fputs(text, stdout);
        }
    }

    /* End the line. */
    putchar('\n');
    /* Return 0 (success). */
    return 0;
}

/* uptime: read /proc/uptime (seconds since boot) and /proc/loadavg
   (average CPU load over the last 1, 5 and 15 minutes). */
static int cmd_uptime(int argc, char **argv)
{
    /* uptime does not use argv; this line only stops an "unused variable" warning. */
    (void)argv;

    /* uptime takes no arguments: otherwise show usage. */
    if (argc != 1)
    {
        fprintf(stderr, "Usage: uptime\n");
        return 1;
    }

    /* /proc/uptime is a file made by the kernel; open it for reading. */
    FILE *file = fopen("/proc/uptime", "r");
    /* Could not open it: print why and fail. */
    if (file == NULL)
    {
        print_errno("uptime", "/proc/uptime");
        return 1;
    }

    /* Seconds since the computer started. */
    double uptime_seconds;
    /* Total idle time of all CPUs (read, but not used). */
    double idle_seconds;

    /* The file holds two numbers, e.g. "6943.12 50123.45": read both. If not, error. */
    if (fscanf(file, "%lf %lf", &uptime_seconds, &idle_seconds) != 2)
    {
        fprintf(stderr, "uptime: invalid /proc/uptime format\n");
        fclose(file);
        return 1;
    }
    /* Close the file. */
    fclose(file);

    /* /proc/loadavg holds the load averages; open it for reading. */
    file = fopen("/proc/loadavg", "r");
    /* Could not open it: print why and fail. */
    if (file == NULL)
    {
        print_errno("uptime", "/proc/loadavg");
        return 1;
    }

    /* The three load averages as text, e.g. "0.54", "0.18", "0.14". */
    char load1[32], load5[32], load15[32];
    /* Read the first three words of the file. If that fails, error. */
    if (fscanf(file, "%31s %31s %31s", load1, load5, load15) != 3)
    {
        fprintf(stderr, "uptime: invalid /proc/loadavg format\n");
        fclose(file);
        return 1;
    }
    /* Close the file. */
    fclose(file);

    /* Whole seconds since start-up (the fraction is dropped). */
    long total_seconds = (long)uptime_seconds;
    /* 86400 seconds = 1 day: how many full days. */
    long days = total_seconds / 86400;
    /* Keep only the seconds left over after the full days. */
    total_seconds %= 86400;
    /* 3600 seconds = 1 hour: how many full hours. */
    long hours = total_seconds / 3600;
    /* Keep only the seconds left over after the full hours. */
    total_seconds %= 3600;
    /* 60 seconds = 1 minute: how many full minutes. */
    long minutes = total_seconds / 60;
    /* The seconds that remain. */
    long seconds = total_seconds % 60;

    /* Print "up ". */
    printf("up ");
    /* Print the days only if there is at least one ("1 day, " or "2 days, "). */
    if (days > 0)
        printf("%ld day%s, ", days, days == 1 ? "" : "s");
    /* Print hh:mm:ss and the three load averages. */
    printf("%02ld:%02ld:%02ld, load average: %s, %s, %s\n",
           hours, minutes, seconds, load1, load5, load15);

    /* Return 0 (success). */
    return 0;
}

/* meminfo: read /proc/meminfo line by line and print the main memory fields. */
static int cmd_meminfo(int argc, char **argv)
{
    /* meminfo does not use argv; this line only stops an "unused variable" warning. */
    (void)argv;

    /* meminfo takes no arguments: otherwise show usage. */
    if (argc != 1)
    {
        fprintf(stderr, "Usage: meminfo\n");
        return 1;
    }

    /* /proc/meminfo is a file made by the kernel; open it for reading. */
    FILE *file = fopen("/proc/meminfo", "r");
    /* Could not open it: print why and fail. */
    if (file == NULL)
    {
        print_errno("meminfo", "/proc/meminfo");
        return 1;
    }

    /* One line of the file, e.g. "MemTotal:   15555040 kB". */
    char line[BUFFER_SIZE];
    /* fgets() reads the file one line at a time, until the end (NULL). */
    while (fgets(line, sizeof(line), file) != NULL)
    {
        /* Keep only the lines that start with one of these field names. */
        if (strncmp(line, "MemTotal:", 9) == 0 ||
            strncmp(line, "MemFree:", 8) == 0 ||
            strncmp(line, "MemAvailable:", 13) == 0 ||
            strncmp(line, "Buffers:", 8) == 0 ||
            strncmp(line, "Cached:", 7) == 0 ||
            strncmp(line, "SwapTotal:", 10) == 0 ||
            strncmp(line, "SwapFree:", 9) == 0)
        {
            /* Print that line. */
            fputs(line, stdout);
        }
    }

    /* A read error happened: print why, close the file, fail. */
    if (ferror(file))
    {
        perror("meminfo: read");
        fclose(file);
        return 1;
    }

    /* Close the file. */
    fclose(file);
    /* Return 0 (success). */
    return 0;
}

/* =========================================================================
 * SECTION 7: Understanding the command line - tokenize (STEP 4), parse (STEP 7)
 * ========================================================================= */

/* If p starts with a shell operator, return it and store its length. */
static char *operator_at(const char *p, int *length)
{
    /* Most operators are 1 character long. */
    *length = 1;
    /* ">>" (append) is 2 characters: check it first, so it is not read as two ">". */
    if (p[0] == '>' && p[1] == '>')
    {
        /* It is 2 characters long. */
        *length = 2;
        /* Return the operator. */
        return ">>";
    }
    /* ">" = redirect output (overwrite). */
    if (p[0] == '>') return ">";
    /* "<" = redirect input. */
    if (p[0] == '<') return "<";
    /* "|" = pipe. */
    if (p[0] == '|') return "|";
    /* "&" = run in the background. */
    if (p[0] == '&') return "&";
    /* Not an operator. */
    return NULL;
}

/* STEP 4: split the line into tokens, in place (no copying).
   Example:  echo "hi there">out.txt  ->  [echo] [hi there] [>] [out.txt]
   Quotes keep spaces inside one token; operators work with or without spaces. */
static int tokenize_command(char *line, char **tokens)
{
    /* How many tokens have been found so far. */
    int count = 0;
    /* p walks through the line one character at a time. */
    char *p = line;
    /* Length of an operator (1 or 2), set by operator_at(). */
    int length;

    /* Continue until the end of the line (leaving room for the NULL at the end of tokens[]). */
    while (*p != '\0' && count < MAX_ARGS - 1)
    {
        /* Skip the spaces between tokens. */
        while (isspace((unsigned char)*p))
            p++;

        /* Only spaces were left: we are done. */
        if (*p == '\0')
            break;

        /* Is there an operator (| < > >> &) at this position? */
        char *op = operator_at(p, &length);
        /* Yes: it is an operator token. */
        if (op != NULL)
        {
            /* Store the operator as the next token. */
            tokens[count++] = op;
            /* Move past it (1 or 2 characters). */
            p += length;
        }
        /* Quoted token: everything up to the closing quote, spaces included. */
        else if (*p == '\'' || *p == '"')
        {
            /* Remember which quote it was (' or ") and step past it. */
            char quote = *p++;
            /* The token starts right after the quote. */
            char *start = p;
            /* dst is where the next character of the token is written. */
            char *dst = p;

            /* Copy characters until the matching closing quote (or the end of the line). */
            while (*p != '\0' && *p != quote)
            {
                /* A backslash keeps the next character as it is (e.g. \" inside quotes). */
                if (*p == '\\' && *(p + 1) != '\0')
                    p++;
                /* Copy one character. */
                *dst++ = *p++;
            }

            /* Step past the closing quote. */
            if (*p == quote)
                p++;

            /* End the token here (this removes the closing quote from it). */
            *dst = '\0';
            /* Store the token. */
            tokens[count++] = start;
        }
        /* Normal word: read until a space or an operator. */
        else
        {
            /* The word starts here. */
            char *start = p;
            /* Move forward until a space, an operator, or the end of the line. */
            while (*p != '\0' && !isspace((unsigned char)*p) &&
                   operator_at(p, &length) == NULL)
                p++;
            /* Store the word. */
            tokens[count++] = start;

            /* Ending the word overwrites the character after it, so an operator
               written without spaces (e.g. "echo hi>a.txt") is saved first. */
            op = operator_at(p, &length);
            /* If we are not at the end of the line: */
            if (*p != '\0')
            {
                /* Put '\0' after the word, so the word becomes its own string. */
                *p = '\0';
                /* Move past the operator (1-2 characters) or past the space (1 character). */
                p += (op != NULL) ? length : 1;
            }
            /* If an operator came right after the word, store it as a token too. */
            if (op != NULL && count < MAX_ARGS - 1)
                tokens[count++] = op;
        }
    }

    /* Mark the end of the token list with NULL. */
    tokens[count] = NULL;
    /* Return how many tokens were found. */
    return count;
}

/* True if a token is one of the operators | < > >> & */
static int is_operator_token(const char *s)
{
    /* Compare the token with each operator. */
    return strcmp(s, "|") == 0 || strcmp(s, "<") == 0 ||
           strcmp(s, ">") == 0 || strcmp(s, ">>") == 0 ||
           strcmp(s, "&") == 0;
}

/* STEP 7: go through tokens[start..end) and separate them into
   argv (the command and its arguments) and the redirection file names.
   Example:  sort < in.txt > out.txt  ->  argv = [sort],
             input_file = in.txt, output_file = out.txt
   Returns the number of words in argv, or -1 on a syntax error. */
static int parse_segment(char **tokens, int start, int end,
                         char **argv, char **input_file,
                         char **output_file, int *append_output)
{
    /* How many words have been put in argv. */
    int argc = 0;
    /* No input file yet. */
    *input_file = NULL;
    /* No output file yet. */
    *output_file = NULL;
    /* Not appending yet (">>" will set this to 1). */
    *append_output = 0;

    /* Look at every token in this part of the line. */
    for (int i = start; i < end; i++)
    {
        /* "<": the next token is the input file. */
        if (strcmp(tokens[i], "<") == 0)
        {
            /* No file name after "<" (end of line, or another operator): error. */
            if (i + 1 >= end || is_operator_token(tokens[i + 1]))
            {
                fprintf(stderr, "myshell: missing input file after '<'\n");
                return -1;
            }
            /* Save the file name and skip over it (++i). */
            *input_file = tokens[++i];
        }
        /* ">" or ">>": the next token is the output file. */
        else if (strcmp(tokens[i], ">") == 0 || strcmp(tokens[i], ">>") == 0)
        {
            /* No file name after it: error. */
            if (i + 1 >= end || is_operator_token(tokens[i + 1]))
            {
                fprintf(stderr, "myshell: missing output file after '%s'\n", tokens[i]);
                return -1;
            }
            /* Save the file name and skip over it (++i). */
            *output_file = tokens[++i];
            /* Remember whether it was ">>" (append = 1) or ">" (overwrite = 0). */
            *append_output = (strcmp(tokens[i - 1], ">>") == 0);
        }
        /* "&" is only allowed at the very end (main() already removed that one): error. */
        else if (strcmp(tokens[i], "&") == 0)
        {
            fprintf(stderr, "myshell: '&' must be at the end of the command\n");
            return -1;
        }
        /* A "|" here is in the wrong place: error. */
        else if (strcmp(tokens[i], "|") == 0)
        {
            fprintf(stderr, "myshell: invalid pipe placement\n");
            return -1;
        }
        /* Anything else is the command or one of its arguments. */
        else
        {
            /* No room left in argv: error. */
            if (argc >= MAX_ARGS - 1)
            {
                fprintf(stderr, "myshell: too many arguments\n");
                return -1;
            }
            /* Add the word to argv. */
            argv[argc++] = tokens[i];
        }
    }

    /* execvp() needs argv to end with NULL. */
    argv[argc] = NULL;
    /* Return the number of words. */
    return argc;
}

/* =========================================================================
 * SECTION 8: Running commands - redirection, fork/exec, pipe, background
 * ========================================================================= */

/* Redirection inside a child process: open() the file, then dup2() it onto
   stdin (fd 0) or stdout (fd 1). The command then reads/writes the file
   without knowing it - it still just uses stdin/stdout. */
static int apply_redirections(const char *input_file, const char *output_file,
                              int append_output)
{
    /* File descriptor of the opened file. */
    int fd;

    /* "< file": the file becomes the new stdin. */
    if (input_file != NULL)
    {
        /* Open the file for reading. */
        fd = open_in_root(input_file, O_RDONLY, 0);
        /* Could not open it: print why and fail. */
        if (fd < 0)
        {
            print_errno("redirect input", input_file);
            return -1;
        }
        /* dup2(): make stdin (fd 0) point to the file. If that fails, print why, close, fail. */
        if (dup2(fd, STDIN_FILENO) < 0)
        {
            perror("dup2");
            close(fd);
            return -1;
        }
        /* fd 0 now points to the file, so this extra descriptor is not needed. */
        close(fd);
    }

    /* "> file" empties the file (O_TRUNC), ">> file" adds to the end (O_APPEND).
       The file becomes the new stdout. */
    if (output_file != NULL)
    {
        /* Open for writing, and create the file if it does not exist. */
        int flags = O_WRONLY | O_CREAT;
        /* ">>" adds to the end (O_APPEND); ">" empties the file first (O_TRUNC). */
        flags |= append_output ? O_APPEND : O_TRUNC;

        /* Open the file; a new file gets the permissions rw-r--r-- (0644). */
        fd = open_in_root(output_file, flags, 0644);
        /* Could not open it: print why and fail. */
        if (fd < 0)
        {
            print_errno("redirect output", output_file);
            return -1;
        }
        /* dup2(): make stdout (fd 1) point to the file. If that fails, print why, close, fail. */
        if (dup2(fd, STDOUT_FILENO) < 0)
        {
            perror("dup2");
            close(fd);
            return -1;
        }
        /* fd 1 now points to the file, so this extra descriptor is not needed. */
        close(fd);
    }

    /* Return 0 (success). */
    return 0;
}

/* Count the words in a NULL-terminated argv list. */
static int count_args(char **args)
{
    /* Start counting at 0. */
    int count = 0;
    /* Move forward until the NULL that marks the end of the list. */
    while (args[count] != NULL)
        count++;
    /* Return the number of words. */
    return count;
}

/* Commands we wrote ourselves in C: for these, no outside program is run.
   cd and exit are listed so they are never passed to execvp(). */
static int is_native_command(const char *name)
{
    /* The names of all commands we implemented ourselves. */
    const char *commands[] = {
        "pwd", "ls", "whoami", "uname", "mkdir", "touch", "rm",
        "cp", "mv", "cat", "echo", "uptime", "meminfo", "clear",
        "history", "help", "cd", "exit"
    };

    /* How many names are in the list (total size / size of one item). */
    size_t count = sizeof(commands) / sizeof(commands[0]);
    /* Compare the name with each one: a match means it is one of ours (return 1). */
    for (size_t i = 0; i < count; i++)
        if (strcmp(name, commands[i]) == 0)
            return 1;

    /* Not one of ours. */
    return 0;
}

/* Call our own C function for a native command (inside the child, STEP 9). */
static int run_native_command(int argc, char **argv)
{
    /* Find the command by its name and call its C function. The function's
       return value (0 = success, 1 = failure) becomes the child's exit status. */
    if (strcmp(argv[0], "pwd") == 0) return cmd_pwd(argc, argv);
    if (strcmp(argv[0], "ls") == 0) return cmd_ls(argc, argv);
    if (strcmp(argv[0], "whoami") == 0) return cmd_whoami(argc, argv);
    if (strcmp(argv[0], "uname") == 0) return cmd_uname(argc, argv);
    if (strcmp(argv[0], "mkdir") == 0) return cmd_mkdir(argc, argv);
    if (strcmp(argv[0], "touch") == 0) return cmd_touch(argc, argv);
    if (strcmp(argv[0], "rm") == 0) return cmd_rm(argc, argv);
    if (strcmp(argv[0], "cp") == 0) return cmd_cp(argc, argv);
    if (strcmp(argv[0], "mv") == 0) return cmd_mv(argc, argv);
    if (strcmp(argv[0], "cat") == 0) return cmd_cat(argc, argv);
    if (strcmp(argv[0], "echo") == 0) return cmd_echo(argc, argv);
    if (strcmp(argv[0], "uptime") == 0) return cmd_uptime(argc, argv);
    if (strcmp(argv[0], "meminfo") == 0) return cmd_meminfo(argc, argv);
    /* clear: clear the screen. */
    if (strcmp(argv[0], "clear") == 0)
    {
        /* Terminal codes: "\033[2J" clears the screen, "\033[H" moves the cursor to the top. */
        printf("\033[2J\033[H");
        /* Send them to the terminal right away. */
        fflush(stdout);
        /* Return 0 (success). */
        return 0;
    }
    /* history (here when used in a pipe, e.g. "history | grep cd"). */
    if (strcmp(argv[0], "history") == 0) return cmd_history(argc, argv);
    /* help (here when used in a pipe, e.g. "help | grep ls"). */
    if (strcmp(argv[0], "help") == 0)
    {
        /* Print the help menu. */
        print_help();
        /* Return 0 (success). */
        return 0;
    }
    /* Not handled here (e.g. cd or exit used inside a pipe). */
    return -1;
}

/* Runs inside a child process, after fork(). It never returns.
   Our own command -> call its C function, then _exit().
   Any other command (wc, grep, sleep, ...) -> execvp(). */
static void child_execute(char **args)
{
    /* Count the words, e.g. "ls -l" gives 2. */
    int argc = count_args(args);

    /* Is it one of our own commands? */
    if (is_native_command(args[0]))
    {
        /* Run our C function, e.g. cmd_ls(). */
        int result = run_native_command(argc, args);
        /* Send any printf() text still waiting in memory to the screen (or file). */
        fflush(NULL);
        /* End the child; the command's result becomes its exit status. */
        _exit(result < 0 ? EXIT_FAILURE : result);
    }

    /* External programs see "/..." and "~..." arguments inside the shell root too. */
    for (int i = 1; args[i] != NULL; i++)
    {
        /* Space for the translated path. */
        char real[PATH_MAX];
        /* Does this argument look like a path from the root ("/..." or "~" or "~/...")? */
        int is_root_path = args[i][0] == '/' ||
                           (args[i][0] == '~' && (args[i][1] == '\0' || args[i][1] == '/'));

        /* If so, translate it to the real path. */
        if (is_root_path && resolve_path(args[i], real, sizeof(real)) == 0)
        {
            /* Copy it to memory that stays valid ("real" disappears after this loop step). */
            char *copy = strdup(real);
            /* Use the copy instead of the original argument. */
            if (copy != NULL)
                args[i] = copy;
        }
    }

    /* execvp() searches the PATH folders for the program and replaces this
       child with it. It only returns if it failed. */
    execvp(args[0], args);
    /* We only get here if execvp() failed. No such program: "command not found". */
    if (errno == ENOENT && strchr(args[0], '/') == NULL)
        fprintf(stderr, "myshell: %s: command not found\n", args[0]);
    /* Some other problem (e.g. no permission): print the system's message. */
    else
        fprintf(stderr, "myshell: %s: %s\n", args[0], strerror(errno));
    /* End the child with code 127, the usual code for "command not found". */
    _exit(127);
}

/* STEP 9: run one command in a new child process.
   Child:  set up redirections, then child_execute().
   Parent: waitpid() until the child ends - or, for a background job (&),
           return at once so the prompt comes back immediately. */
static int execute_external(char **args, const char *input_file,
                            const char *output_file, int append_output,
                            int background)
{
    /* fork() copies the shell. It returns 0 in the child, and the child's
       process ID in the parent. */
    pid_t pid = fork();

    /* fork() failed (e.g. too many processes): print why and fail. */
    if (pid < 0)
    {
        perror("fork");
        return 1;
    }

    /* Child process */
    if (pid == 0)
    {
        /* Connect the < > >> files to stdin/stdout; if that fails, end the child. */
        if (apply_redirections(input_file, output_file, append_output) < 0)
            _exit(EXIT_FAILURE);
        /* Run the command (this never returns). */
        child_execute(args);
    }

    /* Parent process: a background job is not waited for. */
    if (background)
    {
        /* Show the child's process ID, e.g. "[background pid 4321]". */
        printf("[background pid %d]\n", pid);
        /* Go straight back to the prompt. */
        return 0;
    }

    /* Foreground job: status will hold how the child ended. */
    int status;
    /* waitpid() blocks (waits) until the child finishes; if it fails, print why. */
    if (waitpid(pid, &status, 0) < 0)
    {
        perror("waitpid");
        return 1;
    }

    /* If the child ended normally, return its exit code; otherwise return 1. */
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

/* STEP 6: run "left | right".
   pipe() creates a one-way channel: pipefd[1] is the write end,
   pipefd[0] is the read end. Two children are forked:
     child 1 (left):  stdout -> write end   (dup2)
     child 2 (right): stdin  <- read end    (dup2)
   Every process closes the pipe ends it does not use; otherwise the right
   command never sees end-of-file and waits forever. */
static int execute_pipe(char **left_args, const char *left_input,
                        char **right_args, const char *right_output,
                        int right_append, int background)
{
    /* The two ends of the pipe: pipefd[0] = read end, pipefd[1] = write end. */
    int pipefd[2];
    /* pipe() creates the channel; if it fails, print why and fail. */
    if (pipe(pipefd) < 0)
    {
        perror("pipe");
        return 1;
    }

    /* Child 1: the left command writes into the pipe. */
    pid_t left_pid = fork();
    /* fork() failed: print why, close both pipe ends, fail. */
    if (left_pid < 0)
    {
        perror("fork");
        close(pipefd[0]);
        close(pipefd[1]);
        return 1;
    }

    /* Only child 1 runs this block. */
    if (left_pid == 0)
    {
        /* "cmd < file | ...": connect the file to stdin first; end the child if that fails. */
        if (left_input != NULL && apply_redirections(left_input, NULL, 0) < 0)
            _exit(EXIT_FAILURE);

        /* dup2(): stdout (fd 1) now goes into the pipe's write end. If it fails, end the child. */
        if (dup2(pipefd[1], STDOUT_FILENO) < 0)
        {
            perror("dup2");
            _exit(EXIT_FAILURE);
        }
        /* Close the read end: this child only writes. */
        close(pipefd[0]);
        /* Close the extra write end: fd 1 already points to it. */
        close(pipefd[1]);
        /* Run the left command (this never returns). */
        child_execute(left_args);
    }

    /* Child 2: the right command reads from the pipe. */
    pid_t right_pid = fork();
    /* fork() failed: print why, close both pipe ends, wait for child 1, fail. */
    if (right_pid < 0)
    {
        perror("fork");
        close(pipefd[0]);
        close(pipefd[1]);
        waitpid(left_pid, NULL, 0);
        return 1;
    }

    /* Only child 2 runs this block. */
    if (right_pid == 0)
    {
        /* "... | cmd > file": connect stdout to the file first; end the child if that fails. */
        if (right_output != NULL &&
            apply_redirections(NULL, right_output, right_append) < 0)
            _exit(EXIT_FAILURE);

        /* dup2(): stdin (fd 0) now comes from the pipe's read end. If it fails, end the child. */
        if (dup2(pipefd[0], STDIN_FILENO) < 0)
        {
            perror("dup2");
            _exit(EXIT_FAILURE);
        }
        /* Close the extra read end: fd 0 already points to it. */
        close(pipefd[0]);
        /* Close the write end: this child only reads. */
        close(pipefd[1]);
        /* Run the right command (this never returns). */
        child_execute(right_args);
    }

    /* Parent: it does not use the pipe, so it closes the read end... */
    close(pipefd[0]);
    /* ...and the write end (so child 2 sees end-of-file when child 1 finishes). */
    close(pipefd[1]);

    /* Background pipe: show both process IDs and go back to the prompt without waiting. */
    if (background)
    {
        printf("[background pids %d %d]\n", left_pid, right_pid);
        return 0;
    }

    /* Wait for child 1 (the left command) to finish. */
    waitpid(left_pid, NULL, 0);
    /* Wait for child 2 (the right command) to finish. */
    waitpid(right_pid, NULL, 0);
    /* Return 0 (done). */
    return 0;
}

/* STEP 2: collect background jobs that have finished.
   waitpid(-1, ..., WNOHANG) checks any child but returns at once instead of
   blocking. Collecting finished children also stops them staying as zombies. */
static void reap_background_processes(void)
{
    /* Will receive how the child ended (not used further). */
    int status;
    /* The process ID of a finished child. */
    pid_t pid;

    /* Ask "has any child finished?" again and again: > 0 = yes (its PID), 0 = none yet,
       -1 = no children left. Print a message for each finished one. */
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0)
        printf("\n[background process %d finished]\n", pid);
}

/* STEP 8: run cd, echo, help, history or exit inside the shell process (no fork).
   If the line has a redirection (e.g. "echo hi > a.txt"), the shell's own
   stdin/stdout must be changed for a moment:
     1. dup()  - save a copy of the real stdin/stdout
     2. dup2() - point stdin/stdout at the file
     3. run the built-in
     4. dup2() - put the saved copy back
   Returns 2 when the user typed exit, so main() can stop the loop. */
static int run_parent_builtin_with_redirection(int argc, char **argv,
                                               const char *input_file,
                                               const char *output_file,
                                               int append_output,
                                               int *shell_status)
{
    /* Backup copy of the real stdin (-1 = no backup made). */
    int saved_in = -1;
    /* Backup copy of the real stdout (-1 = no backup made). */
    int saved_out = -1;

    /* Save stdin, then point it at the input file. */
    if (input_file != NULL)
    {
        /* dup() makes a backup copy of stdin (fd 0). */
        saved_in = dup(STDIN_FILENO);
        /* The backup failed: print why and fail. */
        if (saved_in < 0)
        {
            perror("dup");
            return 1;
        }
        /* Open the input file. */
        int fd = open_in_root(input_file, O_RDONLY, 0);
        /* Could not open it: print why, throw away the backup, fail. */
        if (fd < 0)
        {
            print_errno("redirect input", input_file);
            close(saved_in);
            return 1;
        }
        /* dup2(): stdin now reads from the file. If it fails, print why, clean up, fail. */
        if (dup2(fd, STDIN_FILENO) < 0)
        {
            perror("dup2");
            close(fd);
            close(saved_in);
            return 1;
        }
        /* fd 0 now points to the file, so this extra descriptor is not needed. */
        close(fd);
    }

    /* Save stdout, then point it at the output file. */
    if (output_file != NULL)
    {
        /* dup() makes a backup copy of stdout (fd 1). */
        saved_out = dup(STDOUT_FILENO);
        /* The backup failed: */
        if (saved_out < 0)
        {
            /* Print why. */
            perror("dup");
            /* If stdin was redirected above, put the real stdin back. */
            if (saved_in >= 0)
            {
                dup2(saved_in, STDIN_FILENO);
                close(saved_in);
            }
            /* Return 1 (failure). */
            return 1;
        }

        /* Write mode, create the file if missing, then append (>>) or empty it first (>). */
        int flags = O_WRONLY | O_CREAT | (append_output ? O_APPEND : O_TRUNC);
        /* Open the output file; a new file gets rw-r--r-- (0644). */
        int fd = open_in_root(output_file, flags, 0644);
        /* Could not open it: */
        if (fd < 0)
        {
            /* Print why. */
            print_errno("redirect output", output_file);
            /* Throw away the stdout backup. */
            close(saved_out);
            /* If stdin was redirected above, put the real stdin back. */
            if (saved_in >= 0)
            {
                dup2(saved_in, STDIN_FILENO);
                close(saved_in);
            }
            /* Return 1 (failure). */
            return 1;
        }
        /* dup2(): stdout now writes into the file. If it fails: */
        if (dup2(fd, STDOUT_FILENO) < 0)
        {
            /* Print why. */
            perror("dup2");
            /* Close the file and throw away the stdout backup. */
            close(fd);
            close(saved_out);
            /* If stdin was redirected above, put the real stdin back. */
            if (saved_in >= 0)
            {
                dup2(saved_in, STDIN_FILENO);
                close(saved_in);
            }
            /* Return 1 (failure). */
            return 1;
        }
        /* fd 1 now points to the file, so this extra descriptor is not needed. */
        close(fd);
    }

    /* Result of the built-in: 0 = success, 1 = failure. */
    int result = 0;
    /* cd: change folder. */
    if (strcmp(argv[0], "cd") == 0)
        result = cmd_cd(argc, argv);
    /* echo: print text. */
    else if (strcmp(argv[0], "echo") == 0)
        result = cmd_echo(argc, argv);
    /* history: show or clear the list. */
    else if (strcmp(argv[0], "history") == 0)
        result = cmd_history(argc, argv);
    /* help: print the menu (help takes no arguments: with arguments it fails). */
    else if (strcmp(argv[0], "help") == 0)
        result = (argc == 1) ? (print_help(), 0) : 1;
    /* exit [status]: check the number is 0-255, restore stdin/stdout,
       then return 2 to tell main() to stop. */
    else if (strcmp(argv[0], "exit") == 0)
    {
        /* More than one number is an error: the shell does not exit. */
        if (argc > 2)
        {
            fprintf(stderr, "exit: too many arguments\n");
            result = 1;
        }
        else
        {
            /* The default exit status is 0. */
            *shell_status = 0;
            /* A number was given, e.g. "exit 3". */
            if (argc == 2)
            {
                /* end will point to the first character that is not a digit. */
                char *end;
                /* Reset errno, so we can tell whether strtol() fails. */
                errno = 0;
                /* Read the number in base 10. */
                long value = strtol(argv[1], &end, 10);
                /* Not a clean number from 0 to 255: error, the shell does not exit. */
                if (errno != 0 || *end != '\0' || value < 0 || value > 255)
                {
                    fprintf(stderr, "exit: status must be 0-255\n");
                    result = 1;
                }
                /* A valid number: it becomes the shell's exit status. */
                else
                    *shell_status = (int)value;
            }
            /* No error: put stdin/stdout back and tell main() to stop. */
            if (result == 0)
            {
                /* Put the real stdin back if it was redirected, and free the backup. */
                if (saved_in >= 0) { dup2(saved_in, STDIN_FILENO); close(saved_in); }
                /* Put the real stdout back if it was redirected, and free the backup. */
                if (saved_out >= 0) { dup2(saved_out, STDOUT_FILENO); close(saved_out); }
                /* 2 means "the user typed exit". */
                return 2;
            }
        }
    }

    /* Make sure all printed text has reached the file before switching back. */
    fflush(stdout);
    /* Put the real stdin back if it was redirected, and free the backup. */
    if (saved_in >= 0) { dup2(saved_in, STDIN_FILENO); close(saved_in); }
    /* Put the real stdout back if it was redirected, and free the backup. */
    if (saved_out >= 0) { dup2(saved_out, STDOUT_FILENO); close(saved_out); }
    /* Return 0 (success) or 1 (failure). */
    return result;
}

/* =========================================================================
 * SECTION 9: main() - the shell loop (STEP 1 to STEP 10)
 * ========================================================================= */

int main(void)
{
    char *line = NULL;          /* the line typed by the user (getline allocates it) */
    size_t line_capacity = 0;   /* size of that memory (getline makes it bigger when needed) */
    int shell_status = 0;       /* exit status returned when the shell ends */

    /* STEP 1: Start-up - find the shell root (the folder containing main.c). */
    if (find_shell_root() < 0)
    {
        /* No root could be found: print an error and stop the program. */
        fprintf(stderr, "myshell: cannot find the shell root\n");
        return EXIT_FAILURE;
    }

    /* The folder the shell was started from. */
    char start_dir[PATH_MAX];
    /* Started outside the root (or the folder is unknown)? Then chdir() into the root.
       If even that fails, print why and stop. */
    if ((getcwd(start_dir, sizeof(start_dir)) == NULL || !path_is_inside_root(start_dir)) &&
        chdir(shell_root) < 0)
    {
        perror("myshell: chdir");
        return EXIT_FAILURE;
    }
    /* Set $PWD to the folder the user sees. */
    update_pwd_env();

    /* Print the welcome banner. */
    printf("====================================\n");
    printf("           MAYESHA'S SHELL                 \n");
    printf("====================================\n");
    printf("Type 'help' for commands.\n\n");

    /* The main loop: it runs once for every command, until exit or Ctrl+D. */
    while (1)
    {
        /* STEP 2: Report finished background jobs, show the prompt, read a line. */
        reap_background_processes();

        /* The folder the user sees, e.g. "/docs". */
        char virtual_path[PATH_MAX];
        /* If we know the folder, print the prompt with it, e.g. "myshell:/docs$ ". */
        if (get_virtual_path(virtual_path, sizeof(virtual_path)) == 0)
            printf("myshell:%s$ ", virtual_path);
        /* If not (e.g. the folder was deleted), print a plain prompt. */
        else
            printf("myshell:$ ");
        /* The prompt has no newline, so push it to the screen now. */
        fflush(stdout);

        /* Read one whole line from the keyboard; getline() makes the buffer big enough. */
        ssize_t length = getline(&line, &line_capacity, stdin);
        /* getline() returns -1 at end of input (Ctrl+D): leave the loop. */
        if (length == -1)
        {
            /* Move to a new line, so the terminal looks tidy. */
            printf("\n");
            /* Leave the loop. */
            break;
        }

        /* Remove the Enter key ('\n') from the end of the line. */
        if (length > 0 && line[length - 1] == '\n')
            line[length - 1] = '\0';

        /* An empty line (just Enter): show the prompt again. */
        if (line[0] == '\0')
            continue;

        /* STEP 3: Save the line in the history. */
        add_history(line);

        /* STEP 4: tokens[] will hold the pieces of the line (words and operators). */
        char *tokens[MAX_ARGS];
        /* Split the line into tokens and count them. */
        int token_count = tokenize_command(line, tokens);
        /* Only spaces were typed: nothing to do. */
        if (token_count == 0)
            continue;

        /* STEP 5: background becomes 1 if the line ends with "&" (do not wait). */
        int background = 0;
        /* Is the last token "&"? */
        if (strcmp(tokens[token_count - 1], "&") == 0)
        {
            /* Remember to run in the background. */
            background = 1;
            /* Remove the "&" from the token list... */
            token_count--;
            /* ...and mark the new end of the list. */
            tokens[token_count] = NULL;
        }

        /* The line was only "&": there is no command to run. */
        if (token_count == 0)
        {
            fprintf(stderr, "myshell: missing command before '&'\n");
            continue;
        }

        /* STEP 6: pipes. pipe_pos = position of the "|" token (-1 = no pipe). */
        int pipe_pos = -1;
        /* How many "|" tokens there are. */
        int pipe_count = 0;
        /* Look at every token. */
        for (int i = 0; i < token_count; i++)
        {
            /* Found a "|": */
            if (strcmp(tokens[i], "|") == 0)
            {
                /* count it, */
                pipe_count++;
                /* and remember where it is. */
                pipe_pos = i;
            }
        }

        /* More than one pipe is not supported: error, back to the prompt. */
        if (pipe_count > 1)
        {
            fprintf(stderr, "myshell: only one pipe is supported\n");
            continue;
        }

        /* Exactly one pipe: "left | right". */
        if (pipe_count == 1)
        {
            /* "|" at the very start or the very end: one side is missing, error. */
            if (pipe_pos == 0 || pipe_pos == token_count - 1)
            {
                fprintf(stderr, "myshell: invalid pipe usage\n");
                continue;
            }

            /* argv of the left command. */
            char *left_args[MAX_ARGS];
            /* argv of the right command. */
            char *right_args[MAX_ARGS];
            /* Redirection files of the left command (NULL = none). */
            char *left_input = NULL, *left_output = NULL;
            /* Redirection files of the right command (NULL = none). */
            char *right_input = NULL, *right_output = NULL;
            /* ">>" flags of both commands. */
            int left_append = 0, right_append = 0;

            /* Parse the tokens before and after the "|"; on an error, back to the prompt. */
            if (parse_segment(tokens, 0, pipe_pos, left_args,
                              &left_input, &left_output, &left_append) < 0 ||
                parse_segment(tokens, pipe_pos + 1, token_count, right_args,
                              &right_input, &right_output, &right_append) < 0)
                continue;

            /* The left output already goes into the pipe and the right input already
               comes from it, so "left > file" or "right < file" is an error. */
            if (left_output != NULL || right_input != NULL)
            {
                fprintf(stderr,
                        "myshell: in a pipe, use input redirection on the first command and output redirection on the second\n");
                continue;
            }

            /* Run both commands connected by a pipe. */
            execute_pipe(left_args, left_input, right_args,
                         right_output, right_append, background);
            /* Back to the prompt. */
            continue;
        }

        /* STEP 7: No pipe. args[] will hold the command and its arguments. */
        char *args[MAX_ARGS];
        /* File after "<" (NULL = none). */
        char *input_file = NULL;
        /* File after ">" or ">>" (NULL = none). */
        char *output_file = NULL;
        /* 1 if it was ">>" (append). */
        int append_output = 0;

        /* Separate the command and its arguments from the < > >> file names. */
        int argc = parse_segment(tokens, 0, token_count, args,
                                 &input_file, &output_file, &append_output);
        /* The line had a mistake (already reported): back to the prompt. */
        if (argc < 0)
            continue;

        /* cd and exit change the shell itself, so they cannot run in the background. */
        if (background &&
            (strcmp(args[0], "cd") == 0 || strcmp(args[0], "exit") == 0))
        {
            fprintf(stderr,
                    "myshell: %s cannot be meaningfully run in background\n",
                    args[0]);
            continue;
        }

        /* STEP 8: Built-ins run inside the shell process itself (no fork). */
        if (strcmp(args[0], "cd") == 0 ||
            strcmp(args[0], "echo") == 0 ||
            strcmp(args[0], "help") == 0 ||
            strcmp(args[0], "history") == 0 ||
            strcmp(args[0], "exit") == 0)
        {
            /* Run it here in the shell, with any < > >> redirection. */
            int result = run_parent_builtin_with_redirection(
                argc, args, input_file, output_file, append_output,
                &shell_status);

            /* 2 means the user typed exit: leave the loop. */
            if (result == 2)
                break;
            /* Otherwise, back to the prompt. */
            continue;
        }

        /* STEP 9: Every other command runs in a child process (fork + exec). */
        execute_external(args, input_file, output_file,
                         append_output, background);
    }

    /* STEP 10: Exit. Free the memory getline() used for the line. */
    free(line);
    /* Free the memory of the history. */
    clear_history();
    /* Return the exit status (0, or the number given to exit). */
    return shell_status;
}
