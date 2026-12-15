/*
 * Copyright (c) 2026 Alon Noy
 */

#include "php_kinetis_eventloop.h"

/* Compiled where configure found epoll (EVENTLOOP_PROBE_BACKEND in config.m4). */
#if defined(EVENTLOOP_HAVE_EPOLL)

#include <errno.h>
#include <sys/epoll.h>
#include <unistd.h>

#define EVENTLOOP_EPOLL_MAX_EVENTS 256

/* An epoll instance is inherited by fork() and shared with the parent: pid
 * is the process that created fd, so that a child creates its own (see
 * eventloop_epoll_after_fork()). */
typedef struct {
	int fd;
	pid_t pid;
	struct epoll_event events[EVENTLOOP_EPOLL_MAX_EVENTS];
} eventloop_epoll;

static void *eventloop_epoll_create(void)
{
	eventloop_epoll *p;
	int fd = epoll_create1(EPOLL_CLOEXEC);

	if (fd < 0) {
		return NULL;
	}

	p = emalloc(sizeof(eventloop_epoll));
	p->fd = fd;
	p->pid = getpid();
	return p;
}

static void eventloop_epoll_destroy(void *poller)
{
	eventloop_epoll *p = poller;

	close(p->fd);
	efree(p);
}

static int eventloop_epoll_update(void *poller, php_socket_t fd, int old_events, int new_events)
{
	eventloop_epoll *p = poller;
	struct epoll_event ev;
	int op, result;

	if (new_events == 0) {
		if (old_events != 0) {
			epoll_ctl(p->fd, EPOLL_CTL_DEL, (int)fd, NULL);
		}
		return 0;
	}

	memset(&ev, 0, sizeof(ev));
	ev.events = ((new_events & EVENTLOOP_EV_READ) ? EPOLLIN : 0) | ((new_events & EVENTLOOP_EV_WRITE) ? EPOLLOUT : 0);
	ev.data.fd = (int)fd;

	/* The kernel's view may differ from old_events (a forced re-registration
	 * of a reused descriptor, or one closed meanwhile): if it already has the
	 * descriptor (EEXIST) or no longer has it (ENOENT), use the other op. */
	op = old_events == 0 ? EPOLL_CTL_ADD : EPOLL_CTL_MOD;
	result = epoll_ctl(p->fd, op, (int)fd, &ev);
	if (result < 0 && errno == (op == EPOLL_CTL_ADD ? EEXIST : ENOENT)) {
		result = epoll_ctl(p->fd, op == EPOLL_CTL_ADD ? EPOLL_CTL_MOD : EPOLL_CTL_ADD, (int)fd, &ev);
	}

	return result < 0 ? errno : 0;
}

static int eventloop_epoll_wait(void *poller, int timeout_ms, eventloop_poller_event_cb cb, void *ctx)
{
	eventloop_epoll *p = poller;
	int count, i;

	/* -1 with errno on failure, which is returned as is. */
	count = epoll_wait(p->fd, p->events, EVENTLOOP_EPOLL_MAX_EVENTS, timeout_ms);
	for (i = 0; i < count; i++) {
		uint32_t revents = p->events[i].events;
		int events = 0;

		if (revents & (EPOLLIN | EPOLLHUP | EPOLLERR | EPOLLRDHUP)) {
			events |= EVENTLOOP_EV_READ;
		}
		if (revents & (EPOLLOUT | EPOLLHUP | EPOLLERR)) {
			events |= EVENTLOOP_EV_WRITE;
		}

		cb(ctx, (php_socket_t)p->events[i].data.fd, events);
	}

	return count;
}

/* Called after a fork() (see eventloop_native_after_fork()). Returns 0 if the
 * instance is the current process's, 1 once the child has its own (nothing
 * is registered with it), or -1 with errno. The child's copy of the
 * inherited descriptor is closed: the instance stays open through the
 * parent's descriptor, and the parent's registrations are unchanged. */
static int eventloop_epoll_after_fork(void *poller)
{
	eventloop_epoll *p = poller;
	pid_t pid = getpid();
	int fd;

	if (p->pid == pid) {
		return 0;
	}

	fd = epoll_create1(EPOLL_CLOEXEC);
	if (fd < 0) {
		return -1;
	}

	close(p->fd);
	p->fd = fd;
	p->pid = pid;
	return 1;
}

const eventloop_poller_ops eventloop_poller_epoll = {
	.name = "epoll",
	.create = eventloop_epoll_create,
	.destroy = eventloop_epoll_destroy,
	.update = eventloop_epoll_update,
	.wait = eventloop_epoll_wait,
	.after_fork = eventloop_epoll_after_fork,
};

#endif /* EVENTLOOP_HAVE_EPOLL */
