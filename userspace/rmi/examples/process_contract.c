// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include <rmi/process.h>
#include <rmi/thread.h>
#include <errno.h>
#include <spawn.h>
#include <signal.h>
#include <sys/wait.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { printf("process_contract: line %d failed errno=%d\n", __LINE__, errno); return 1; } } while (0)

struct wait_result { int pid, status, result, error; };

static void *wait_child(void *opaque) {
    struct wait_result *w = opaque;
    w->result = rmi_process_wait(w->pid, &w->status);
    w->error = errno;
    return NULL;
}

int main(int argc, char **argv) {
    char cwd[256], before[256];
    if (argc > 1 && !strcmp(argv[1], "posix")) {
        CHECK(!strcmp(argv[0], "custom argv0"));
        CHECK(argc == 3 && !strcmp(argv[2], ""));
        CHECK(getenv("RMI_CONTRACT") && !strcmp(getenv("RMI_CONTRACT"), "x=y"));
        return 51;
    }
    if (argc > 1 && !strcmp(argv[1], "child")) {
        CHECK(argc == 4 && !strcmp(argv[2], "") && !strcmp(argv[3], "a b"));
        CHECK(getcwd(cwd, sizeof(cwd)) && !strcmp(cwd, "/"));
        CHECK(getenv("RMI_CONTRACT") && !strcmp(getenv("RMI_CONTRACT"), "x=y"));
        CHECK(rmi_process_wait(rmi_process_self(), NULL) == -1);
        return 37;
    }
    if (argc > 2 && !strcmp(argv[1], "deny")) {
        int parent = atoi(argv[2]);
        CHECK(parent > 0);
        CHECK(rmi_process_wait(parent, NULL) == -1 && errno == EACCES);
        CHECK(rmi_process_kill(parent) == -1 && errno == EACCES);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "race")) {
        sleep_ms(100);
        return 43;
    }
    if (argc > 1 && !strcmp(argv[1], "delay")) {
        sleep_ms(10000);
        return 99;
    }
    CHECK(argc >= 1 && argv[0][0] == '/');
    CHECK(getcwd(before, sizeof(before)));
    char *args[] = {"child", "", "a b", NULL};
    char *env[] = {"RMI_CONTRACT=x=y", NULL};
    int status = 0;
    int pid = rmi_process_spawn_options(argv[0], args, env, "/");
    CHECK(pid > 0);
    CHECK(rmi_process_wait(pid, &status) == pid && status == 37);
    CHECK(rmi_process_wait(pid, &status) == -1 && errno == ENOENT);
    CHECK(getcwd(cwd, sizeof(cwd)) && !strcmp(cwd, before));
    CHECK(rmi_process_spawn_options(argv[0], args, env, "/nonexistent-rmi-contract") == -1);
    CHECK(getcwd(cwd, sizeof(cwd)) && !strcmp(cwd, before));
    char *delay[] = {"delay", NULL};
    pid = rmi_process_spawn_options(argv[0], delay, NULL, NULL);
    CHECK(pid > 0);
    CHECK(rmi_process_try_wait(pid, &status) == 0);
    CHECK(rmi_process_kill(pid) == 0);
    CHECK(rmi_process_wait(pid, &status) == pid && RMI_PROCESS_SIGNALED(status));
    CHECK(rmi_process_try_wait(pid, &status) == -1 && errno == ENOENT);
    char parent_pid[32];
    snprintf(parent_pid, sizeof(parent_pid), "%d", rmi_process_self());
    char *deny[] = {"deny", parent_pid, NULL};
    pid = rmi_process_spawn_options(argv[0], deny, NULL, NULL);
    CHECK(pid > 0 && rmi_process_wait(pid, &status) == pid && status == 0);

    char *race[] = {"race", NULL};
    pid = rmi_process_spawn_options(argv[0], race, NULL, NULL);
    CHECK(pid > 0);
    struct wait_result a = { .pid = pid }, b = { .pid = pid };
    rmi_thread_t t1, t2;
    CHECK(rmi_thread_create(&t1, wait_child, &a) == 0);
    CHECK(rmi_thread_create(&t2, wait_child, &b) == 0);
    CHECK(rmi_thread_join(t1, NULL) == 0);
    CHECK(rmi_thread_join(t2, NULL) == 0);
    CHECK((a.result == pid && a.status == 43 && b.result == -1 && b.error == ENOENT) ||
          (b.result == pid && b.status == 43 && a.result == -1 && a.error == ENOENT));
    pid_t posix_pid = -1;
    char *posix_args[] = {"custom argv0", "posix", "", NULL};
    CHECK(posix_spawn(&posix_pid, argv[0], NULL, NULL, posix_args, env) == 0 && posix_pid > 0);
    CHECK(waitpid(posix_pid, &status, 0) == posix_pid && WIFEXITED(status) && WEXITSTATUS(status) == 51);
    CHECK(waitpid(posix_pid, &status, 0) == -1 && errno == ECHILD);
    posix_spawnattr_t attr = {0};
    CHECK(posix_spawn(&posix_pid, argv[0], NULL, &attr, posix_args, env) == EOPNOTSUPP);
    char *posix_delay[] = {"custom argv0", "delay", NULL};
    CHECK(posix_spawn(&posix_pid, argv[0], NULL, NULL, posix_delay, NULL) == 0);
    CHECK(waitpid(posix_pid, &status, WNOHANG) == 0);
    CHECK(kill(posix_pid, SIGTERM) == -1 && errno == EOPNOTSUPP);
    CHECK(kill(posix_pid, SIGKILL) == 0);
    CHECK(waitpid(posix_pid, &status, 0) == posix_pid && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
    puts("process_contract: PASS");
    return 0;
}
