#define _GNU_SOURCE
#include <errno.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

typedef struct {
    int32_t valid;
    int32_t tid;
    int32_t policy;
    int32_t prio;
    int32_t nice;
} planck_rtprio_saved_t;

#if defined(__linux__)

#include <dlfcn.h>
#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

/* Minimal D-Bus ABI definitions so we can dynamically call RealtimeKit1 via
 * libdbus-1.so.3 when present on desktop Linux without a hard link dependency. */
typedef struct DBusConnection DBusConnection;
typedef struct DBusMessage DBusMessage;
typedef uint32_t dbus_bool_t;

typedef struct {
    const char *name;
    const char *message;
    unsigned int dummy1 : 1;
    unsigned int dummy2 : 1;
    unsigned int dummy3 : 1;
    unsigned int dummy4 : 1;
    unsigned int dummy5 : 1;
    void *padding1;
} DBusError;

#define PLANCK_DBUS_BUS_SYSTEM 1
#define PLANCK_DBUS_TYPE_INT32 ((int)'i')
#define PLANCK_DBUS_TYPE_UINT64 ((int)'t')
#define PLANCK_DBUS_TYPE_INVALID ((int)'\0')

typedef void (*fn_dbus_error_init)(DBusError *);
typedef dbus_bool_t (*fn_dbus_error_is_set)(const DBusError *);
typedef void (*fn_dbus_error_free)(DBusError *);
typedef DBusConnection *(*fn_dbus_bus_get_private)(int, DBusError *);
typedef void (*fn_dbus_connection_close)(DBusConnection *);
typedef void (*fn_dbus_connection_unref)(DBusConnection *);
typedef DBusMessage *(*fn_dbus_message_new_method_call)(
    const char *, const char *, const char *, const char *);
typedef dbus_bool_t (*fn_dbus_message_append_args)(DBusMessage *, int, ...);
typedef DBusMessage *(*fn_dbus_connection_send_with_reply_and_block)(
    DBusConnection *, DBusMessage *, int, DBusError *);
typedef void (*fn_dbus_message_unref)(DBusMessage *);
typedef dbus_bool_t (*fn_dbus_set_error_from_message)(DBusError *, DBusMessage *);

int32_t planck_rtprio_gettid(void) {
    return (int32_t)syscall(SYS_gettid);
}

int32_t planck_rtprio_set_fifo(int32_t tid, int32_t prio) {
    struct sched_param param;
    memset(&param, 0, sizeof(param));
    param.sched_priority = prio;
    if (sched_setscheduler((pid_t)tid, SCHED_FIFO, &param) == 0) {
        return 0;
    }
    return -1;
}

int32_t planck_rtprio_set_pthread_fifo(int32_t prio) {
    struct sched_param param;
    memset(&param, 0, sizeof(param));
    param.sched_priority = prio;
    int rc = pthread_setschedparam(pthread_self(), SCHED_FIFO, &param);
    if (rc != 0) {
        errno = rc;
        return -1;
    }
    return 0;
}

int32_t planck_rtprio_set_nice(int32_t tid, int32_t nice_val) {
    errno = 0;
    if (setpriority(PRIO_PROCESS, (id_t)tid, nice_val) != 0) {
        if (errno == 0) {
            errno = EPERM;
        }
        return -1;
    }
    return 0;
}

int32_t planck_rtprio_rtkit_high_priority(int32_t tid, int32_t nice_val) {
    if (tid <= 0) {
        errno = EINVAL;
        return -1;
    }

    void *lib = dlopen("libdbus-1.so.3", RTLD_LAZY | RTLD_LOCAL);
    if (!lib) {
        lib = dlopen("libdbus-1.so", RTLD_LAZY | RTLD_LOCAL);
    }
    if (!lib) {
        errno = ENOENT;
        return -1;
    }

    fn_dbus_error_init p_err_init = (fn_dbus_error_init)dlsym(lib, "dbus_error_init");
    fn_dbus_error_is_set p_err_is_set = (fn_dbus_error_is_set)dlsym(lib, "dbus_error_is_set");
    fn_dbus_error_free p_err_free = (fn_dbus_error_free)dlsym(lib, "dbus_error_free");
    fn_dbus_bus_get_private p_bus_get = (fn_dbus_bus_get_private)dlsym(lib, "dbus_bus_get_private");
    fn_dbus_connection_close p_conn_close = (fn_dbus_connection_close)dlsym(lib, "dbus_connection_close");
    fn_dbus_connection_unref p_conn_unref = (fn_dbus_connection_unref)dlsym(lib, "dbus_connection_unref");
    fn_dbus_message_new_method_call p_msg_new = (fn_dbus_message_new_method_call)dlsym(lib, "dbus_message_new_method_call");
    fn_dbus_message_append_args p_msg_append = (fn_dbus_message_append_args)dlsym(lib, "dbus_message_append_args");
    fn_dbus_connection_send_with_reply_and_block p_send = (fn_dbus_connection_send_with_reply_and_block)dlsym(lib, "dbus_connection_send_with_reply_and_block");
    fn_dbus_message_unref p_msg_unref = (fn_dbus_message_unref)dlsym(lib, "dbus_message_unref");
    fn_dbus_set_error_from_message p_err_from_msg = (fn_dbus_set_error_from_message)dlsym(lib, "dbus_set_error_from_message");

    if (!p_err_init || !p_err_is_set || !p_err_free || !p_bus_get || !p_conn_close ||
        !p_conn_unref || !p_msg_new || !p_msg_append || !p_send || !p_msg_unref) {
        dlclose(lib);
        errno = ENOSYS;
        return -1;
    }

    DBusError err;
    p_err_init(&err);

    DBusConnection *conn = p_bus_get(PLANCK_DBUS_BUS_SYSTEM, &err);
    if (!conn || p_err_is_set(&err)) {
        if (conn) {
            p_conn_close(conn);
            p_conn_unref(conn);
        }
        p_err_free(&err);
        dlclose(lib);
        errno = ECONNREFUSED;
        return -1;
    }

    DBusMessage *msg = p_msg_new(
        "org.freedesktop.RealtimeKit1",
        "/org/freedesktop/RealtimeKit1",
        "org.freedesktop.RealtimeKit1",
        "MakeThreadHighPriority"
    );
    if (!msg) {
        p_conn_close(conn);
        p_conn_unref(conn);
        p_err_free(&err);
        dlclose(lib);
        errno = ENOMEM;
        return -1;
    }

    uint64_t u_tid = (uint64_t)(uint32_t)tid;
    int32_t i_nice = nice_val;
    int32_t result = -1;
    int saved_errno = EPERM;

    if (p_msg_append(msg, PLANCK_DBUS_TYPE_UINT64, &u_tid, PLANCK_DBUS_TYPE_INT32, &i_nice, PLANCK_DBUS_TYPE_INVALID)) {
        DBusMessage *reply = p_send(conn, msg, 1000, &err);
        if (reply) {
            if (p_err_from_msg && p_err_from_msg(&err, reply)) {
                saved_errno = EPERM;
            } else if (!p_err_is_set(&err)) {
                result = 0;
            }
            p_msg_unref(reply);
        } else {
            saved_errno = EPERM;
        }
    } else {
        saved_errno = ENOMEM;
    }

    p_msg_unref(msg);
    p_conn_close(conn);
    p_conn_unref(conn);
    p_err_free(&err);
    dlclose(lib);

    if (result != 0) {
        errno = saved_errno;
    }
    return result;
}

int32_t planck_rtprio_snapshot(planck_rtprio_saved_t *out) {
    if (!out) {
        errno = EINVAL;
        return -1;
    }
    memset(out, 0, sizeof(*out));
    int32_t tid = planck_rtprio_gettid();
    int policy = sched_getscheduler((pid_t)tid);
    if (policy < 0) {
        return -1;
    }
    struct sched_param param;
    memset(&param, 0, sizeof(param));
    if (sched_getparam((pid_t)tid, &param) != 0) {
        return -1;
    }
    errno = 0;
    int nice_val = getpriority(PRIO_PROCESS, (id_t)tid);
    if (nice_val == -1 && errno != 0) {
        return -1;
    }
    out->valid = 1;
    out->tid = tid;
    out->policy = policy;
    out->prio = param.sched_priority;
    out->nice = nice_val;
    return 0;
}

int32_t planck_rtprio_restore(const planck_rtprio_saved_t *saved) {
    if (!saved || !saved->valid) {
        return 0;
    }
    struct sched_param param;
    memset(&param, 0, sizeof(param));
    param.sched_priority = saved->prio;
    int sched_rc = sched_setscheduler((pid_t)saved->tid, saved->policy, &param);
    int sched_err = (sched_rc != 0) ? errno : 0;

    errno = 0;
    int nice_rc = setpriority(PRIO_PROCESS, (id_t)saved->tid, saved->nice);
    int nice_err = (nice_rc != 0) ? errno : 0;

    if (sched_rc != 0 && nice_rc != 0) {
        errno = sched_err != 0 ? sched_err : (nice_err != 0 ? nice_err : EPERM);
        return -1;
    }
    return 0;
}

#elif defined(__APPLE__)

#include <pthread.h>
#include <pthread/qos.h>

int32_t planck_rtprio_gettid(void) {
    uint64_t tid = 0;
    pthread_threadid_np(NULL, &tid);
    return (int32_t)tid;
}

int32_t planck_rtprio_set_fifo(int32_t tid, int32_t prio) {
    (void)tid;
    (void)prio;
    int rc = pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    if (rc != 0) {
        errno = rc;
        return -1;
    }
    return 0;
}

int32_t planck_rtprio_set_pthread_fifo(int32_t prio) {
    return planck_rtprio_set_fifo(0, prio);
}

int32_t planck_rtprio_set_nice(int32_t tid, int32_t nice_val) {
    (void)tid;
    (void)nice_val;
    errno = ENOSYS;
    return -1;
}

int32_t planck_rtprio_rtkit_high_priority(int32_t tid, int32_t nice_val) {
    (void)tid;
    (void)nice_val;
    errno = ENOSYS;
    return -1;
}

int32_t planck_rtprio_snapshot(planck_rtprio_saved_t *out) {
    if (!out) {
        errno = EINVAL;
        return -1;
    }
    memset(out, 0, sizeof(*out));
    qos_class_t qos = QOS_CLASS_DEFAULT;
    int rel = 0;
    if (pthread_get_qos_class_np(pthread_self(), &qos, &rel) != 0) {
        return -1;
    }
    out->valid = 1;
    out->tid = planck_rtprio_gettid();
    out->policy = (int32_t)qos;
    out->prio = rel;
    out->nice = 0;
    return 0;
}

int32_t planck_rtprio_restore(const planck_rtprio_saved_t *saved) {
    if (!saved || !saved->valid) {
        return 0;
    }
    int rc = pthread_set_qos_class_self_np((qos_class_t)saved->policy, saved->prio);
    if (rc != 0) {
        errno = rc;
        return -1;
    }
    return 0;
}

#else

int32_t planck_rtprio_gettid(void) { return 0; }
int32_t planck_rtprio_set_fifo(int32_t tid, int32_t prio) { (void)tid; (void)prio; errno = ENOSYS; return -1; }
int32_t planck_rtprio_set_pthread_fifo(int32_t prio) { (void)prio; errno = ENOSYS; return -1; }
int32_t planck_rtprio_set_nice(int32_t tid, int32_t nice_val) { (void)tid; (void)nice_val; errno = ENOSYS; return -1; }
int32_t planck_rtprio_rtkit_high_priority(int32_t tid, int32_t nice_val) { (void)tid; (void)nice_val; errno = ENOSYS; return -1; }
int32_t planck_rtprio_snapshot(planck_rtprio_saved_t *out) { if (out) { memset(out, 0, sizeof(*out)); } return 0; }
int32_t planck_rtprio_restore(const planck_rtprio_saved_t *saved) { (void)saved; return 0; }

#endif
