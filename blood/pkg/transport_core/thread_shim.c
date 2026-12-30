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
} planck_thread_saved_t;

#if defined(__linux__)

#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

static int32_t planck_thread_gettid(void) {
    return (int32_t)syscall(SYS_gettid);
}

int32_t planck_thread_set_fifo(int32_t tid, int32_t prio) {
    struct sched_param param;
    memset(&param, 0, sizeof(param));
    param.sched_priority = prio;
    /* A media thread may start others, such as a GPU driver's compilers. They
     * keep the ordinary class. */
    if (sched_setscheduler((pid_t)tid, SCHED_FIFO | SCHED_RESET_ON_FORK, &param) == 0) {
        return 0;
    }
    return -1;
}

int32_t planck_thread_snapshot(planck_thread_saved_t *out) {
    if (!out) {
        errno = EINVAL;
        return -1;
    }
    memset(out, 0, sizeof(*out));
    int32_t tid = planck_thread_gettid();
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

int32_t planck_thread_restore(const planck_thread_saved_t *saved) {
    if (!saved || !saved->valid) {
        return 0;
    }
    struct sched_param param;
    memset(&param, 0, sizeof(param));
    param.sched_priority = saved->prio;
    int sched_rc = sched_setscheduler((pid_t)saved->tid, saved->policy, &param);
    if (sched_rc != 0 && errno == EPERM && !(saved->policy & SCHED_RESET_ON_FORK)) {
        /* Only a privileged thread may take that flag back. It means nothing
         * to a thread of the ordinary class. */
        sched_rc = sched_setscheduler((pid_t)saved->tid, saved->policy | SCHED_RESET_ON_FORK, &param);
    }
    int sched_err = (sched_rc != 0) ? errno : 0;

    errno = 0;
    int nice_rc = setpriority(PRIO_PROCESS, (id_t)saved->tid, saved->nice);
    int nice_err = (nice_rc != 0) ? errno : 0;

    if (sched_rc != 0 || nice_rc != 0) {
        errno = sched_err != 0 ? sched_err : (nice_err != 0 ? nice_err : EPERM);
        return -1;
    }
    return 0;
}

#elif defined(__APPLE__)

#include <pthread.h>
#include <pthread/qos.h>

static int32_t planck_thread_gettid(void) {
    uint64_t tid = 0;
    pthread_threadid_np(NULL, &tid);
    return (int32_t)tid;
}

int32_t planck_thread_set_fifo(int32_t tid, int32_t prio) {
    (void)tid;
    (void)prio;
    int rc = pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    if (rc != 0) {
        errno = rc;
        return -1;
    }
    return 0;
}

int32_t planck_thread_snapshot(planck_thread_saved_t *out) {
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
    out->tid = planck_thread_gettid();
    out->policy = (int32_t)qos;
    out->prio = rel;
    out->nice = 0;
    return 0;
}

int32_t planck_thread_restore(const planck_thread_saved_t *saved) {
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

int32_t planck_thread_set_fifo(int32_t tid, int32_t prio) { (void)tid; (void)prio; errno = ENOSYS; return -1; }
int32_t planck_thread_snapshot(planck_thread_saved_t *out) { if (out) { memset(out, 0, sizeof(*out)); } return 0; }
int32_t planck_thread_restore(const planck_thread_saved_t *saved) { (void)saved; return 0; }

#endif
