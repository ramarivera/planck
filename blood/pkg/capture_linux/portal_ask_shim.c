/*
 * One screen-share request on a thread of its own. The portal may show a dialog
 * and answer minutes later, which a stream that has to share again cannot wait for.
 */

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

uint8_t *planck_portal_screencast_start(
    const uint8_t *restore_token, size_t restore_token_len, uint32_t timeout_ms,
    uint32_t *node_out, int32_t *fd_out, int32_t *geom_out, size_t geom_len,
    uint8_t *new_token_out, size_t new_token_cap, size_t *new_token_len_out,
    uint8_t *err_out, size_t err_cap);
void planck_portal_screencast_close(uint8_t *raw);

typedef struct {
    uint8_t *session;
    uint32_t node;
    int32_t fd;
    int32_t geom[4];
    uint8_t token[512];
    size_t token_len;
    uint8_t err[256];
} answer_t;

static struct {
    pthread_mutex_t mu;
    pthread_cond_t answered;
    enum { ASK_IDLE, ASK_RUNNING, ASK_DONE } state;
    /* Nobody wants the answer any more. */
    bool dropped;
    /* The desktop ended the last share, so the user chooses the next one. */
    bool anew;
    uint8_t token[512];
    size_t token_len;
    uint32_t timeout_ms;
    answer_t answer;
} g = { .mu = PTHREAD_MUTEX_INITIALIZER, .answered = PTHREAD_COND_INITIALIZER };

static void give_back(answer_t *a) {
    if (a->fd >= 0) close(a->fd);
    if (a->session) planck_portal_screencast_close(a->session);
}

static void *asker(void *arg) {
    (void)arg;
    answer_t a;
    memset(&a, 0, sizeof(a));
    a.fd = -1;
    /* The question does not change while the state is ASK_RUNNING. */
    a.session = planck_portal_screencast_start(
        g.token, g.token_len, g.timeout_ms, &a.node, &a.fd, a.geom, 4u,
        a.token, sizeof(a.token), &a.token_len, a.err, sizeof(a.err));
    pthread_mutex_lock(&g.mu);
    bool dropped = g.dropped;
    g.dropped = false;
    g.answer = a;
    g.state = dropped ? ASK_IDLE : ASK_DONE;
    pthread_cond_broadcast(&g.answered);
    pthread_mutex_unlock(&g.mu);
    if (dropped) give_back(&a);
    return NULL;
}

/* Asks unless a request is under way already. 1 while it is unanswered, 0 once
 * planck_portal_answer has something or could ask by itself. */
int32_t planck_portal_ask(const uint8_t *token, size_t token_len, uint32_t timeout_ms) {
    pthread_mutex_lock(&g.mu);
    if (g.state == ASK_IDLE) {
        g.token_len = token && token_len <= sizeof(g.token) && !g.anew ? token_len : 0u;
        if (g.token_len > 0u) memcpy(g.token, token, g.token_len);
        g.timeout_ms = timeout_ms;
        pthread_attr_t attr;
        pthread_t thread;
        if (pthread_attr_init(&attr) == 0) {
            (void)pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
            if (pthread_create(&thread, &attr, asker, NULL) == 0) {
                g.state = ASK_RUNNING;
                g.anew = false;
            }
            (void)pthread_attr_destroy(&attr);
        }
    }
    g.dropped = false;
    int32_t waiting = g.state == ASK_RUNNING ? 1 : 0;
    pthread_mutex_unlock(&g.mu);
    return waiting;
}

/* The next request goes without the token that would share again unasked. */
void planck_portal_ask_anew(void) {
    pthread_mutex_lock(&g.mu);
    g.anew = true;
    pthread_mutex_unlock(&g.mu);
}

/* Hands over the answer, waiting for one that is under way. asked is 0 when
 * there was no request. The session is NULL when the portal refused. */
uint8_t *planck_portal_answer(
    int32_t *asked, uint32_t *node_out, int32_t *fd_out, int32_t *geom_out, size_t geom_len,
    uint8_t *token_out, size_t token_cap, size_t *token_len_out, uint8_t *err_out, size_t err_cap
) {
    if (!asked || !node_out || !fd_out || !geom_out || geom_len < 4u || !token_len_out) return NULL;
    *asked = 0;
    pthread_mutex_lock(&g.mu);
    g.dropped = false;
    while (g.state == ASK_RUNNING) pthread_cond_wait(&g.answered, &g.mu);
    if (g.state == ASK_IDLE) {
        pthread_mutex_unlock(&g.mu);
        return NULL;
    }
    answer_t a = g.answer;
    g.state = ASK_IDLE;
    pthread_mutex_unlock(&g.mu);
    *asked = 1;
    *node_out = a.node;
    *fd_out = a.fd;
    memcpy(geom_out, a.geom, sizeof(a.geom));
    *token_len_out = token_out && a.token_len <= token_cap ? a.token_len : 0u;
    if (*token_len_out > 0u) memcpy(token_out, a.token, *token_len_out);
    if (err_out && err_cap > 0u) {
        size_t n = strnlen((const char *)a.err, sizeof(a.err));
        if (n > err_cap - 1u) n = err_cap - 1u;
        memcpy(err_out, a.err, n);
        err_out[n] = 0;
    }
    return a.session;
}

/* The stream that asked is over. A share granted later is given back at once. */
void planck_portal_drop(void) {
    pthread_mutex_lock(&g.mu);
    answer_t a;
    bool unused = g.state == ASK_DONE;
    if (unused) {
        a = g.answer;
        g.state = ASK_IDLE;
    } else if (g.state == ASK_RUNNING) {
        g.dropped = true;
    }
    pthread_mutex_unlock(&g.mu);
    if (unused) give_back(&a);
}
