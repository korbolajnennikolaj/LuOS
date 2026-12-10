// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// mp_demo.c — processes and scheduler through librmi (the C twin of
// userspace/rmi/rust/mp_demo/mp_demo.rs).
//
// Started without arguments the program is the parent: it spawns three
// copies of its own executable (the child mode below), polls one with
// rmi_process_try_wait(), kills another one and reaps it, waits for the
// last one, lists the process table and prints a scheduler snapshot.
//
// "mp_demo child <name> <exit-code> <sleep-ms>" is the child mode: it
// prints its arguments and environment, sleeps and exits with the code.

#include <errno.h>
#include <rmi/process.h>
#include <rmi/scheduler.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* Prints an exit status: the exit code, or the signal that killed the
 * process. */
static void print_status(int status) {
    if (RMI_PROCESS_SIGNALED(status))
        printf("signal %d", status & ~RMI_PROCESS_EXIT_SIGNAL);
    else
        printf("exit status %d", status);
}

/* "what: pid N", or the errno of the failed call. */
static void show_pid(const char *what, int pid, int err) {
    if (pid < 0)
        printf("%s: error (errno %d)\n", what, err);
    else
        printf("%s: pid %d\n", what, pid);
}

/* Child mode: "mp_demo child <name> <exit-code> <sleep-ms>". */
static int child(int argc, char **argv) {
    const char *name = argc > 2 ? argv[2] : "?";
    int code = argc > 3 ? atoi(argv[3]) : 0;
    unsigned int ms = argc > 4 ? (unsigned int)atoi(argv[4]) : 0;
    /* The environment follows the NULL terminator of argv on the stack
     * (System V ABI); rmi_start.c hands only argc and argv to main(). */
    char **env = argv + argc + 1;
    char cwd[256];
    int i;

    printf("child %s: pid %d, cwd %s, argv = [", name, rmi_process_self(),
           getcwd(cwd, sizeof(cwd)) ? cwd : "?");
    for (i = 0; i < argc; i++) printf("%s\"%s\"", i ? " " : "", argv[i]);
    printf("]\n");
    printf("child %s: environment = [", name);
    for (i = 0; env[i]; i++) printf("%s%s", i ? ", " : "", env[i]);
    printf("]\n");
    if (ms) sleep_ms(ms);
    printf("child %s: exiting with code %d\n", name, code);
    return code;
}

/* Parent mode: spawn, try_wait, kill, wait, list, scheduler. */
int main(int argc, char **argv) {
    static char text[12288];
    static struct rmi_scheduler_task tasks[64];
    struct rmi_process_info info;
    struct rmi_scheduler_core core;
    char *alice_args[] = {"child", "alice", "7", "400", NULL};
    char *bob_args[] = {"child", "bob", "3", "60000", NULL};
    char *carol_args[] = {"child", "carol", "0", "150", NULL};
    char *dave_args[] = {"child", "dave", "5", "0", NULL};
    char *alice_env[] = {"DEMO=spawn_env", "LANG=rmi", NULL};
    const char *me = argc > 0 && argv[0] && argv[0][0] ? argv[0] : "/mp_demo";
    int alice, bob, carol, dave, polls, r, i, n;
    int status = 0;

    if (argc >= 2 && strcmp(argv[1], "child") == 0) return child(argc, argv);

    printf("== mp_demo parent: ");
    if (rmi_process_info(rmi_process_self(), &info) == 0)
        printf("pid %d, exe %s, ", info.pid, info.exe);
    else
        printf("pid %d, ", rmi_process_self());
    printf("%d processes in the table\n", rmi_process_count());

    alice = rmi_process_spawn_env(me, alice_args, alice_env);
    show_pid("[spawn]    alice, args + env", alice, errno);
    bob = rmi_process_spawn(me, bob_args);
    show_pid("[spawn]    bob, args", bob, errno);
    carol = rmi_process_spawn(me, carol_args);
    show_pid("[spawn]    carol, args", carol, errno);

    /* the full record of a child is readable by its parent */
    if (alice > 0) {
        if (rmi_process_info(alice, &info) == 0)
            printf("[info]     pid %d: name=%s exe=%s cwd=%s threads=%d done=%d\n", info.pid, info.name, info.exe,
                   info.cwd, info.threads, info.done);
        else
            printf("[info]     pid %d: error (errno %d)\n", alice, errno);
    }

    /* try_wait does not block: poll until alice exited */
    if (alice > 0) {
        status = 0;
        polls = 0;
        do {
            polls++;
            r = rmi_process_try_wait(alice, &status);
            if (r == 0 && polls == 1) printf("[try_wait] pid %d is still running\n", alice);
            if (r == 0) sleep_ms(10);
        } while (r == 0 && polls < 200);
        if (r > 0) {
            printf("[try_wait] pid %d exited with ", alice);
            print_status(status);
            printf(" after %d polls\n", polls);
        } else {
            printf("[try_wait] pid %d: %s\n", alice, r == 0 ? "still running, giving up" : "error");
        }
        /* the pid is reaped now: asking again is an error */
        r = rmi_process_try_wait(alice, &status);
        printf("[try_wait] pid %d again: %s\n", alice,
               r < 0 ? "error (unknown or already reaped)" : "a status");
    }

    /* kill stops bob; wait() reaps him */
    if (bob > 0) {
        if (rmi_process_kill(bob) == 0)
            printf("[kill]     pid %d killed\n", bob);
        else
            printf("[kill]     pid %d: error (errno %d)\n", bob, errno);
        r = rmi_process_wait(bob, &status);
        if (r > 0) {
            printf("[wait]     pid %d reaped: ", bob);
            print_status(status);
            printf("\n");
        } else {
            printf("[wait]     pid %d: error (errno %d)\n", bob, errno);
        }
    }

    /* waitpid() with RMI_WNOHANG returns at once; wait() blocks */
    if (carol > 0) {
        r = rmi_process_waitpid(carol, &status, RMI_WNOHANG);
        printf("[waitpid]  pid %d with RMI_WNOHANG: %s\n", carol,
               r == 0 ? "still running" : r > 0 ? "exited" : "error");
        r = rmi_process_wait(carol, &status);
        if (r > 0) {
            printf("[wait]     pid %d exited with ", carol);
            print_status(status);
            printf("\n");
        } else {
            printf("[wait]     pid %d: error (errno %d)\n", carol, errno);
        }
    }

    dave = rmi_process_spawn(me, dave_args);
    show_pid("[spawn]    dave, args", dave, errno);
    if (dave > 0) {
        r = rmi_process_wait(dave, &status);
        if (r > 0) {
            printf("[wait]     pid %d exited with ", dave);
            print_status(status);
            printf("\n");
        } else {
            printf("[wait]     pid %d: error (errno %d)\n", dave, errno);
        }
    }

    /* A child starts in the directory this process selected with chdir(): after chdir("/") the
     * executable is reached through its path below the root, although the shell that started
     * mp_demo stands in another directory. */
    {
        static char here[256], rel[320];
        char *erin_args[] = {"child", "erin", "9", "0", NULL};
        const char *base = me[0] == '/' ? me + 1 : me;
        int erin, n = 0;

        /* the same executable, named relative to the root directory */
        if (me[0] != '/' && getcwd(here, sizeof(here)) && here[0] == '/' && here[1])
            n = snprintf(rel, sizeof(rel), "%s/%s", here + 1, base);
        else
            n = snprintf(rel, sizeof(rel), "%s", base);
        if (n < 0 || (size_t)n >= sizeof(rel)) {
            printf("[chdir]    \"%s\" does not fit into %u bytes\n", base, (unsigned)sizeof(rel));
        } else if (chdir("/") != 0) {
            printf("[chdir]    chdir(\"/\"): error (errno %d)\n", errno);
        } else {
            erin = rmi_process_spawn(rel, erin_args);
            if (erin > 0 && rmi_process_wait(erin, &status) > 0 && status == 9)
                printf("[chdir]    child started through \"%s\" after chdir(\"/\"), exit status %d\n", rel, status);
            else
                printf("[chdir]    child through \"%s\": pid %d, status %d\n", rel, erin, status);
        }
    }

    /* the whole process table */
    n = rmi_process_list(text, sizeof(text));
    if (n >= 0)
        printf("[list]     process table (%d bytes):\n%s", n, text);
    else
        printf("[list]     error (errno %d)\n", errno);

    /* the scheduler */
    n = rmi_scheduler_cores();
    printf("[scheduler] %d tasks on %d cores, %lld ticks\n", rmi_scheduler_tasks(), n, rmi_scheduler_ticks());
    for (i = 0; i < n; i++) {
        if (rmi_scheduler_core_info(i, &core) == 0)
            printf("[core %d]   running=%d busy=%llu idle=%llu steals=%llu switches=%llu\n", core.core, core.running,
                   core.busy_ticks, core.idle_ticks, core.steals, core.switches);
        else
            printf("[core %d]   error (errno %d)\n", i, errno);
    }
    r = rmi_scheduler_task_info(tasks, 64);
    if (r >= 0) {
        printf("[snapshot] %d tasks:\n", r);
        for (i = 0; i < r; i++)
            printf("  tid=%u name=%s state=%d prio=%d core=%d ticks=%llu switches=%llu\n", tasks[i].tid,
                   tasks[i].name, tasks[i].state, tasks[i].priority, tasks[i].core, tasks[i].run_ticks,
                   tasks[i].switches);
    } else {
        printf("[snapshot] error (errno %d)\n", errno);
    }
    r = rmi_scheduler_snapshot(text, sizeof(text));
    if (r >= 0) printf("[snapshot] raw text (%d bytes):\n%s", r, text);
    rmi_scheduler_yield();
    return 0;
}
