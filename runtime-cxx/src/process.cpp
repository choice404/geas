// Program steps: a command run in the caller's context with no shell, its
// exit read back as a Result on the instance. posix_spawn sets the child up
// with no application code after the fork, stdin from /dev/null, the two
// output paths appended to when named, every other descriptor closed, and
// the signal mask and the handled signals put back to their defaults. A
// cancel polled every few milliseconds terminates the child, then kills it
// after a grace period, and reaps it either way. The order of every step is
// the C runtime's process.c
#include "signal.hpp"

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "core.hpp"
#include "values.hpp"

extern char** environ;

namespace geas::rt {

namespace {

constexpr int64_t processCancelGraceMs = 200;
constexpr long processPollMs = 10;

enum : uint32_t { ProcessExited = 0, ProcessSignaled = 1, ProcessSpawnFailed = 2 };

// Ok(Unit) with no payload, Err(variant(payload)) with one
Status processResult(GeasContract* c, uint32_t variant, const GeasValue* payload, GeasValue* out) {
    GeasValue* boxed = instanceBox(c);
    if (!boxed) return Status::OOM;
    *boxed = GeasValue{};
    if (payload) {
        GeasValue* field = instanceBox(c);
        if (!field) return Status::OOM;
        *field = *payload;
        boxed->ty = GEAS_TY_SUM;
        boxed->tag = variant;
        boxed->as.list.data = field;
        boxed->as.list.len = boxed->as.list.cap = 1;
    } else {
        boxed->ty = GEAS_TY_UNIT;
    }
    *out = GeasValue{};
    out->ty = GEAS_TY_RESULT;
    out->tag = payload ? 1 : 0;
    out->as.box = boxed;
    return Status::Ok;
}

Status processFailure(GeasContract* c, int error, GeasValue* out) {
    char reason[256];
    const char* message = strerror_r(error, reason, sizeof(reason));
    GeasValue payload{};
    Status st = stringCopyInto(c, reinterpret_cast<const uint8_t*>(message), strlen(message),
                               payload);
    if (st != Status::Ok) return st;
    return processResult(c, ProcessSpawnFailed, &payload, out);
}

// A String with no interior NUL, as a malloc'd C string
int processString(const GeasValue& value, char** out) {
    if (value.ty != GEAS_TY_STRING || (value.as.s.len && !value.as.s.ptr)) return EINVAL;
    if (value.as.s.len >= SIZE_MAX) return E2BIG;
    if (value.as.s.len && memchr(value.as.s.ptr, 0, value.as.s.len)) return EINVAL;
    *out = static_cast<char*>(malloc(static_cast<size_t>(value.as.s.len) + 1));
    if (!*out) return ENOMEM;
    if (value.as.s.len) memcpy(*out, value.as.s.ptr, value.as.s.len);
    (*out)[value.as.s.len] = 0;
    return 0;
}

void processFreeArgv(char** argv) {
    if (!argv) return;
    for (size_t i = 0; argv[i]; ++i) free(argv[i]);
    free(argv);
}

// The program then every argument, ended by a null
int processArgv(const GeasValue* fields, char*** out) {
    const auto* arguments = static_cast<const GeasValue*>(fields[1].as.list.data);
    uint64_t count = fields[1].as.list.len;
    if (count > SIZE_MAX / sizeof(char*) - 2) return E2BIG;
    auto** argv = static_cast<char**>(calloc(static_cast<size_t>(count) + 2, sizeof(char*)));
    if (!argv) return ENOMEM;
    int error = processString(fields[0], &argv[0]);
    for (uint64_t i = 0; !error && i < count; ++i) error = processString(arguments[i], &argv[i + 1]);
    if (error) {
        processFreeArgv(argv);
        return error;
    }
    *out = argv;
    return 0;
}

int processActions(posix_spawn_file_actions_t* actions, const char* stdoutPath,
                   const char* stderrPath) {
    int error = posix_spawn_file_actions_addopen(actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    if (!error && *stdoutPath) {
        error = posix_spawn_file_actions_addopen(actions, STDOUT_FILENO, stdoutPath,
                                                 O_WRONLY | O_CREAT | O_APPEND, 0644);
    }
    if (!error && *stderrPath) {
        error = posix_spawn_file_actions_addopen(actions, STDERR_FILENO, stderrPath,
                                                 O_WRONLY | O_CREAT | O_APPEND, 0644);
    }
    if (error) return error;
    // Even descriptors the host opened meanwhile close in the child
    return posix_spawn_file_actions_addclosefrom_np(actions, 3);
}

int processAttributes(posix_spawnattr_t* attributes) {
    sigset_t mask;
    sigset_t defaults;
    sigemptyset(&mask);
    sigemptyset(&defaults);
    for (int number : {SIGTERM, SIGINT, SIGHUP, SIGQUIT, SIGPIPE}) sigaddset(&defaults, number);
    int error = posix_spawnattr_setsigmask(attributes, &mask);
    if (!error) error = posix_spawnattr_setsigdefault(attributes, &defaults);
    if (!error) {
        error = posix_spawnattr_setflags(attributes, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
    }
    return error;
}

int processSpawn(char** argv, const char* stdoutPath, const char* stderrPath, pid_t* child) {
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
    int error = posix_spawn_file_actions_init(&actions);
    if (error) return error;
    error = posix_spawnattr_init(&attributes);
    if (error) {
        posix_spawn_file_actions_destroy(&actions);
        return error;
    }
    error = processActions(&actions, stdoutPath, stderrPath);
    if (!error) error = processAttributes(&attributes);
    if (!error) error = posix_spawn(child, argv[0], &actions, &attributes, argv, environ);
    posix_spawnattr_destroy(&attributes);
    posix_spawn_file_actions_destroy(&actions);
    return error;
}

int processLaunch(const GeasValue* fields, pid_t* child) {
    char** argv = nullptr;
    char* stdoutPath = nullptr;
    char* stderrPath = nullptr;
    int error = processArgv(fields, &argv);
    if (!error) error = processString(fields[2], &stdoutPath);
    if (!error) error = processString(fields[3], &stderrPath);
    if (!error) error = processSpawn(argv, stdoutPath, stderrPath, child);
    processFreeArgv(argv);
    free(stdoutPath);
    free(stderrPath);
    return error;
}

int processSignal(pid_t child, int number) {
    if (kill(child, number) == 0 || errno == ESRCH) return 0;
    return errno;
}

int processReap(pid_t child, int* status) {
    for (;;) {
        if (waitpid(child, status, 0) == child) return 0;
        if (errno != EINTR) return errno;
    }
}

// SIGTERM at the first cancel seen, SIGKILL and the reap once the grace
// period passed. Answers an errno, 0 when the cancel goes on waiting
int processCancel(pid_t child, int64_t* deadline, int* status, bool* isDone) {
    timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return errno;
    int64_t ms = static_cast<int64_t>(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
    if (!*deadline) {
        *deadline = ms + processCancelGraceMs;
        return processSignal(child, SIGTERM);
    }
    if (ms < *deadline) return 0;
    *isDone = true;
    int error = processSignal(child, SIGKILL);
    return error ? error : processReap(child, status);
}

int processWait(GeasContract* c, pid_t child, int* status) {
    int64_t deadline = 0;
    for (;;) {
        pid_t waited = waitpid(child, status, WNOHANG);
        if (waited == child) return 0;
        if (waited < 0) {
            if (errno == EINTR) continue;
            return errno;
        }
        bool isDone = false;
        int error = cancelRequested(c) ? processCancel(child, &deadline, status, &isDone) : 0;
        if (error || isDone) return error;
        timespec delay = {0, processPollMs * 1000000L};
        if (nanosleep(&delay, nullptr) != 0 && errno != EINTR) return errno;
    }
}

bool processCommand(const GeasValue& command) {
    if (command.ty != GEAS_TY_RECORD || command.as.list.len != 4 || !command.as.list.data) {
        return false;
    }
    const auto* fields = static_cast<const GeasValue*>(command.as.list.data);
    if (fields[0].ty != GEAS_TY_STRING || fields[1].ty != GEAS_TY_LIST ||
        fields[2].ty != GEAS_TY_STRING || fields[3].ty != GEAS_TY_STRING) {
        return false;
    }
    return fields[1].as.list.elem_ty == GEAS_TY_STRING &&
           !(fields[1].as.list.len && !fields[1].as.list.data);
}

// A wait that failed kills and reaps the child before the failure answers
void processCleanup(pid_t child, int error, int* status) {
    if (error == ECHILD) return;
    int cleanup = processSignal(child, SIGKILL);
    if (cleanup) fprintf(stderr, "[libgeasrt] process signal: %s\n", strerror(cleanup));
    cleanup = processReap(child, status);
    if (cleanup && cleanup != ECHILD) {
        fprintf(stderr, "[libgeasrt] process cleanup: %s\n", strerror(cleanup));
    }
}

}  // namespace

Status processRun(GeasContract* c, const GeasValue* args, size_t nargs, GeasValue* out) {
    if (nargs != 1 || !processCommand(args[0])) return Status::Type;
    pid_t child;
    int error = processLaunch(static_cast<const GeasValue*>(args[0].as.list.data), &child);
    if (error) return processFailure(c, error, out);
    int status = 0;
    error = processWait(c, child, &status);
    if (error) {
        processCleanup(child, error, &status);
        return processFailure(c, error, out);
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return processResult(c, 0, nullptr, out);
    GeasValue payload{};
    payload.ty = GEAS_TY_INT;
    payload.as.i = WIFEXITED(status) ? WEXITSTATUS(status) : WTERMSIG(status);
    uint32_t variant = WIFEXITED(status) ? ProcessExited : ProcessSignaled;
    return processResult(c, variant, &payload, out);
}

}  // namespace geas::rt
