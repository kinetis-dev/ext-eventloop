/*
 * Copyright (c) 2026 Alon Noy
 */

#include "php_kinetis_eventloop.h"

/* Compiled where configure found poll() (EVENTLOOP_PROBE_BACKEND in config.m4). */
#if defined(EVENTLOOP_HAVE_POLL)

#include <errno.h>
#include <poll.h>
#if defined(__APPLE__)
# include <fcntl.h>
#endif

typedef struct {
	HashTable fds; /* fd => events */
	struct pollfd *pfds;
	uint32_t capacity;
} eventloop_poll;

static void *eventloop_poll_create(void)
{
	eventloop_poll *p = emalloc(sizeof(eventloop_poll));

	zend_hash_init(&p->fds, 16, NULL, NULL, 0);
	p->pfds = NULL;
	p->capacity = 0;
	return p;
}

static void eventloop_poll_destroy(void *poller)
{
	eventloop_poll *p = poller;

	zend_hash_destroy(&p->fds);
	if (p->pfds) {
		efree(p->pfds);
	}
	efree(p);
}

static int eventloop_poll_update(void *poller, php_socket_t fd, int old_events, int new_events)
{
	eventloop_poll *p = poller;

	if (new_events == 0) {
		zend_hash_index_del(&p->fds, (zend_ulong)fd);
	} else {
		zval events;
		ZVAL_LONG(&events, new_events);
		zend_hash_index_update(&p->fds, (zend_ulong)fd, &events);
	}

	return 0;
}

static int eventloop_poll_wait(void *poller, int timeout_ms, eventloop_poller_event_cb cb, void *ctx)
{
	eventloop_poll *p = poller;
	uint32_t count = zend_hash_num_elements(&p->fds), n = 0, i;
	zend_ulong fd;
	zval *events;
	int result;

	if (count > p->capacity) {
		p->capacity = count;
		p->pfds = safe_erealloc(p->pfds, count, sizeof(struct pollfd), 0);
	}

	ZEND_HASH_FOREACH_NUM_KEY_VAL(&p->fds, fd, events) {
		p->pfds[n].fd = (int)fd;
		p->pfds[n].events = ((Z_LVAL_P(events) & EVENTLOOP_EV_READ) ? POLLIN : 0)
			| ((Z_LVAL_P(events) & EVENTLOOP_EV_WRITE) ? POLLOUT : 0);
		p->pfds[n].revents = 0;
		n++;
	} ZEND_HASH_FOREACH_END();

	result = poll(p->pfds, (nfds_t)n, timeout_ms);
	if (result <= 0) {
		return result;
	}

	for (i = 0; i < n; i++) {
		short revents = p->pfds[i].revents;
		int ready = 0;

		if (!revents) {
			continue;
		}

		if (revents & POLLNVAL) {
#if defined(__APPLE__)
			/* macOS poll() answers POLLNVAL for devices it cannot poll, such
			 * as /dev/null, although they are open: stream_select() (select())
			 * reports them ready, and so does this. A descriptor that is
			 * really closed is still skipped. */
			if (fcntl(p->pfds[i].fd, F_GETFD) != -1) {
				ready = ((p->pfds[i].events & POLLIN) ? EVENTLOOP_EV_READ : 0)
					| ((p->pfds[i].events & POLLOUT) ? EVENTLOOP_EV_WRITE : 0);
				cb(ctx, (php_socket_t)p->pfds[i].fd, ready);
			}
#endif
			continue;
		}

		if (revents & (POLLIN | POLLHUP | POLLERR | POLLPRI)) {
			ready |= EVENTLOOP_EV_READ;
		}
		if (revents & (POLLOUT | POLLHUP | POLLERR)) {
			ready |= EVENTLOOP_EV_WRITE;
		}

		cb(ctx, (php_socket_t)p->pfds[i].fd, ready);
	}

	return result;
}

/* No kernel state to recreate after fork(): no after_fork. */
const eventloop_poller_ops eventloop_poller_poll = {
	.name = "poll",
	.create = eventloop_poll_create,
	.destroy = eventloop_poll_destroy,
	.update = eventloop_poll_update,
	.wait = eventloop_poll_wait,
};

#endif /* EVENTLOOP_HAVE_POLL */
