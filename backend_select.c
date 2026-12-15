/*
 * Copyright (c) 2026 Alon Noy
 */

#include "php_kinetis_eventloop.h"

/* Always compiled: the backend of last resort, and the only one on Windows. */

#include <errno.h>
#if defined(PHP_WIN32)
# include "win32/select.h"
#else
# include <sys/select.h>
#endif

typedef struct {
	HashTable fds; /* fd => events */
} eventloop_select;

static void *eventloop_select_create(void)
{
	eventloop_select *p = emalloc(sizeof(eventloop_select));

	zend_hash_init(&p->fds, 16, NULL, NULL, 0);
	return p;
}

static void eventloop_select_destroy(void *poller)
{
	eventloop_select *p = poller;

	zend_hash_destroy(&p->fds);
	efree(p);
}

static int eventloop_select_update(void *poller, php_socket_t fd, int old_events, int new_events)
{
	eventloop_select *p = poller;

	if (new_events == 0) {
		zend_hash_index_del(&p->fds, (zend_ulong)fd);
		return 0;
	}

#if !defined(PHP_WIN32)
	if (fd < 0 || fd >= FD_SETSIZE) {
		return ERANGE;
	}
#endif

	{
		zval events;
		ZVAL_LONG(&events, new_events);
		zend_hash_index_update(&p->fds, (zend_ulong)fd, &events);
	}

	return 0;
}

static int eventloop_select_wait(void *poller, int timeout_ms, eventloop_poller_event_cb cb, void *ctx)
{
	eventloop_select *p = poller;
	fd_set rfds, wfds, efds;
	struct timeval tv, *tvp = NULL;
	php_socket_t max_fd = 0;
	zend_ulong key;
	zval *events;
	int result;

	if (timeout_ms >= 0) {
		tv.tv_sec = timeout_ms / 1000;
		tv.tv_usec = (timeout_ms % 1000) * 1000;
		tvp = &tv;
	}

#if defined(PHP_WIN32)
	if (zend_hash_num_elements(&p->fds) == 0) {
		/* Winsock's select() refuses empty sets. */
		Sleep(timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms);
		return 0;
	}
#endif

	FD_ZERO(&rfds);
	FD_ZERO(&wfds);
	FD_ZERO(&efds);

	ZEND_HASH_FOREACH_NUM_KEY_VAL(&p->fds, key, events) {
		php_socket_t fd = (php_socket_t)key;

		if (Z_LVAL_P(events) & EVENTLOOP_EV_READ) {
			PHP_SAFE_FD_SET(fd, &rfds);
		}
		if (Z_LVAL_P(events) & EVENTLOOP_EV_WRITE) {
			PHP_SAFE_FD_SET(fd, &wfds);
#if defined(PHP_WIN32)
			/* Failed connection attempts are indicated via except on Windows. */
			PHP_SAFE_FD_SET(fd, &efds);
#endif
		}
		if (fd > max_fd) {
			max_fd = fd;
		}
	} ZEND_HASH_FOREACH_END();

	result = select((int)max_fd + 1, &rfds, &wfds, &efds, tvp);
	if (result <= 0) {
		return result;
	}

	ZEND_HASH_FOREACH_NUM_KEY(&p->fds, key) {
		php_socket_t fd = (php_socket_t)key;
		int ready = (PHP_SAFE_FD_ISSET(fd, &rfds) ? EVENTLOOP_EV_READ : 0)
			| (PHP_SAFE_FD_ISSET(fd, &wfds) || PHP_SAFE_FD_ISSET(fd, &efds) ? EVENTLOOP_EV_WRITE : 0);

		if (ready != 0) {
			cb(ctx, fd, ready);
		}
	} ZEND_HASH_FOREACH_END();

	return result;
}

/* No kernel state to recreate after fork(): no after_fork. */
const eventloop_poller_ops eventloop_poller_select = {
	.name = "select",
	.create = eventloop_select_create,
	.destroy = eventloop_select_destroy,
	.update = eventloop_select_update,
	.wait = eventloop_select_wait,
};
