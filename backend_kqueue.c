/*
 * Copyright (c) 2026 Alon Noy
 */

#include "php_kinetis_eventloop.h"

/* Compiled where configure found kqueue (EVENTLOOP_PROBE_BACKEND in config.m4). */
#if defined(EVENTLOOP_HAVE_KQUEUE)

#include <errno.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/event.h>
#include <sys/time.h>
#include <unistd.h>

#define EVENTLOOP_KQUEUE_MAX_EVENTS 256

/* A kqueue is not inherited by fork(): in a child, fd is not a kqueue of
 * the child's, and the child may have reused its number for another
 * descriptor. pid is the process that created fd. */
typedef struct {
	int fd;
	pid_t pid;
	struct kevent events[EVENTLOOP_KQUEUE_MAX_EVENTS];
} eventloop_kqueue;

static int eventloop_kqueue_open(void)
{
	int fd = kqueue();

	if (fd >= 0) {
		fcntl(fd, F_SETFD, FD_CLOEXEC);
	}

	return fd;
}

static void *eventloop_kqueue_create(void)
{
	eventloop_kqueue *p;
	int fd = eventloop_kqueue_open();

	if (fd < 0) {
		return NULL;
	}

	p = emalloc(sizeof(eventloop_kqueue));
	p->fd = fd;
	p->pid = getpid();
	return p;
}

static void eventloop_kqueue_destroy(void *poller)
{
	eventloop_kqueue *p = poller;

	/* In a forked child, fd is not ours: it may be a descriptor the child
	 * opened since, which closing would take away from it. */
	if (p->pid == getpid()) {
		close(p->fd);
	}
	efree(p);
}

/* Returns 0 if the kqueue is the current process's, 1 once a new one has
 * been created in a forked child (nothing is registered with it), or -1
 * with errno if creating it failed. */
static int eventloop_kqueue_after_fork(void *poller)
{
	eventloop_kqueue *p = poller;
	pid_t pid = getpid();
	int fd;

	if (EXPECTED(p->pid == pid)) {
		return 0;
	}

	fd = eventloop_kqueue_open();
	if (fd < 0) {
		return -1;
	}

	/* The parent's descriptor number is left alone (see destroy). */
	p->fd = fd;
	p->pid = pid;
	return 1;
}

static int eventloop_kqueue_update(void *poller, php_socket_t fd, int old_events, int new_events)
{
	eventloop_kqueue *p = poller;
	struct kevent changes[2], results[2];
	struct timespec zero = {0, 0};
	int count = 0, i, result;

	/* old_events == 0 with new_events != 0 may be a forced re-registration of
	 * a reused descriptor whose kernel state is unknown: delete the filters
	 * that are not wanted as well (ENOENT is ignored below). */
	bool unknown = old_events == 0 && new_events != 0;

	if ((new_events & EVENTLOOP_EV_READ) && !(old_events & EVENTLOOP_EV_READ)) {
		EV_SET(&changes[count++], fd, EVFILT_READ, EV_ADD | EV_RECEIPT, 0, 0, NULL);
	} else if (!(new_events & EVENTLOOP_EV_READ) && ((old_events & EVENTLOOP_EV_READ) || unknown)) {
		EV_SET(&changes[count++], fd, EVFILT_READ, EV_DELETE | EV_RECEIPT, 0, 0, NULL);
	}

	if ((new_events & EVENTLOOP_EV_WRITE) && !(old_events & EVENTLOOP_EV_WRITE)) {
		EV_SET(&changes[count++], fd, EVFILT_WRITE, EV_ADD | EV_RECEIPT, 0, 0, NULL);
	} else if (!(new_events & EVENTLOOP_EV_WRITE) && ((old_events & EVENTLOOP_EV_WRITE) || unknown)) {
		EV_SET(&changes[count++], fd, EVFILT_WRITE, EV_DELETE | EV_RECEIPT, 0, 0, NULL);
	}

	if (count == 0) {
		return 0;
	}

	result = kevent(p->fd, changes, count, results, count, &zero);
	if (result < 0) {
		return errno;
	}

	for (i = 0; i < result; i++) {
		if ((results[i].flags & EV_ERROR) && results[i].data != 0) {
			int error = (int)results[i].data;

			/* Removing a filter of a closed descriptor is not an error. */
			if ((changes[i].flags & EV_DELETE) && (error == ENOENT || error == EBADF)) {
				continue;
			}

			return error;
		}
	}

	return 0;
}

static int eventloop_kqueue_wait(void *poller, int timeout_ms, eventloop_poller_event_cb cb, void *ctx)
{
	eventloop_kqueue *p = poller;
	struct timespec ts, *tsp = NULL;
	int count, i;

	if (timeout_ms >= 0) {
		ts.tv_sec = timeout_ms / 1000;
		ts.tv_nsec = (long)(timeout_ms % 1000) * 1000000L;
		tsp = &ts;
	}

	/* -1 with errno on failure, which is returned as is. */
	count = kevent(p->fd, NULL, 0, p->events, EVENTLOOP_KQUEUE_MAX_EVENTS, tsp);
	for (i = 0; i < count; i++) {
		const struct kevent *ev = &p->events[i];
		int events = ev->filter == EVFILT_READ ? EVENTLOOP_EV_READ
			: ev->filter == EVFILT_WRITE ? EVENTLOOP_EV_WRITE : 0;

		/* An EV_ERROR entry reports a failed change, not readiness. */
		if (events != 0 && !(ev->flags & EV_ERROR)) {
			cb(ctx, (php_socket_t)ev->ident, events);
		}
	}

	return count;
}

const eventloop_poller_ops eventloop_poller_kqueue = {
	.name = "kqueue",
	.create = eventloop_kqueue_create,
	.destroy = eventloop_kqueue_destroy,
	.update = eventloop_kqueue_update,
	.wait = eventloop_kqueue_wait,
	.after_fork = eventloop_kqueue_after_fork,
};

#endif /* EVENTLOOP_HAVE_KQUEUE */
