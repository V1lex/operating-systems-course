#include "scheduler.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

int stopped = 0;

void handle_signal(int signal_number) {
    (void)signal_number;
    stopped = 1;
}

int ready(const Graph* graph, size_t index) {
    if (graph->jobs[index].pid != 0 || graph->jobs[index].finished) {
        return 0;
    }
    for (size_t i = 0; i < graph->count; i++) {
        if (graph->edges[i * graph->count + index] && !graph->jobs[i].finished) {
            return 0;
        }
    }
    return 1;
}

int start_job(Job* job) {
    pid_t pid = fork();
    if (pid == -1) {
        perror("fork");
        return 0;
    }
    if (pid == 0) {
        if (setpgid(0, 0) == -1) {
            exit(1);
        }
        signal(SIGINT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        execl("/bin/sh", "sh", "-c", job->command, (char*)NULL);
        exit(1);
    }
    job->pid = pid;
    if (setpgid(pid, pid) == -1 && errno != EACCES && errno != ESRCH) {
        perror("setpgid");
        return 0;
    }
    printf("Запущена задача %s (PID %ld).\n", job->name, (long)pid);
    fflush(stdout);
    return 1;
}

void stop_jobs(Graph* graph) {
    for (size_t i = 0; i < graph->count; i++) {
        if (graph->jobs[i].pid > 0) {
            if (kill(-graph->jobs[i].pid, SIGKILL) == -1 && errno != ESRCH) {
                perror("kill");
            }
            if (kill(graph->jobs[i].pid, SIGKILL) == -1 && errno != ESRCH) {
                perror("kill");
            }
        }
    }
    for (size_t i = 0; i < graph->count; i++) {
        if (graph->jobs[i].pid > 0) {
            while (waitpid(graph->jobs[i].pid, NULL, 0) == -1 && errno == EINTR) {
            }
            graph->jobs[i].pid = 0;
        }
    }
}

int collect_job(Graph* graph, int options, size_t* running, size_t* completed) {
    int status;
    pid_t pid = waitpid(-1, &status, options);
    if (pid == 0) {
        return 0;
    }
    if (pid == -1) {
        if (errno == EINTR && !stopped) {
            return 0;
        }
        if (!stopped) {
            perror("waitpid");
        }
        return -1;
    }
    for (size_t i = 0; i < graph->count; i++) {
        Job* job = &graph->jobs[i];
        if (job->pid != pid) {
            continue;
        }
        job->pid = 0;
        (*running)--;
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            if (kill(-pid, SIGKILL) == -1 && errno != ESRCH) {
                perror("kill");
            }
            fprintf(stderr, "Ошибка выполнения задачи %s", job->name);
            if (WIFEXITED(status)) {
                fprintf(stderr, ": код %d", WEXITSTATUS(status));
            }
            if (WIFSIGNALED(status)) {
                fprintf(stderr, ": сигнал %d", WTERMSIG(status));
            }
            fprintf(stderr, ".\n");
            return -1;
        }
        job->finished = 1;
        (*completed)++;
        printf("Завершена задача %s.\n", job->name);
        fflush(stdout);
        return 1;
    }
    fprintf(stderr, "Ошибка: неизвестный дочерний процесс.\n");
    return -1;
}

int run_graph(Graph* graph) {
    struct sigaction action = {0}, old_int, old_term;
    action.sa_handler = handle_signal;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, &old_int) == -1) {
        perror("sigaction");
        return 0;
    }
    if (sigaction(SIGTERM, &action, &old_term) == -1) {
        perror("sigaction");
        sigaction(SIGINT, &old_int, NULL);
        return 0;
    }
    size_t running = 0, completed = 0;
    int ok = 1;
    while (completed < graph->count && !stopped) {
        int result = 0;
        while (running > 0 && (result = collect_job(graph, WNOHANG, &running, &completed)) > 0) {
        }
        if (result < 0 || stopped) {
            ok = 0;
            break;
        }
        for (size_t i = 0; i < graph->count && running < graph->limit && !stopped; i++) {
            if (ready(graph, i)) {
                if (!start_job(&graph->jobs[i])) {
                    ok = 0;
                    break;
                }
                running++;
            }
        }
        if (!ok || stopped) {
            break;
        }
        if (completed == graph->count) {
            break;
        }
        if (running == 0) {
            fprintf(stderr, "Ошибка: нет задач, готовых к запуску.\n");
            ok = 0;
            break;
        }
        if (collect_job(graph, 0, &running, &completed) < 0) {
            ok = 0;
            break;
        }
    }
    if (stopped) {
        fprintf(stderr, "Выполнение прервано.\n");
        ok = 0;
    }
    if (!ok) {
        stop_jobs(graph);
    }
    sigaction(SIGINT, &old_int, NULL);
    sigaction(SIGTERM, &old_term, NULL);
    return ok;
}
