/*
 * Copyright (c) 2026 Alon Noy
 *
 * Backend of Kinetis\EventLoop\Driver\NativeDriver: streams are watched by a
 * native poller (epoll, kqueue, poll or select), timers use the driver's
 * timer queue and signals are delivered through sigaction() and a
 * self-pipe that wakes the poller.
 *
 * Dispatch order mirrors StreamSelectDriver: pending signals, readable
 * streams, writable streams, expired timers.
 */

#include "php_kinetis_eventloop.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#if !defined(PHP_WIN32)
# include <fcntl.h>
# include <signal.h>
# include <sys/stat.h>
# include <unistd.h>
#endif

#if defined(ZTS) || !defined(PHP_WIN32)
# include <pthread.h>
#endif
#if !defined(PHP_WIN32) && defined(COMPILE_DL_KINETIS_EVENTLOOP)
# include <dlfcn.h>
#endif

/* {{{ Poller selection */
static const eventloop_poller_ops *const eventloop_pollers[] = {
#if defined(EVENTLOOP_HAVE_EPOLL)
	&eventloop_poller_epoll,
#endif
#if defined(EVENTLOOP_HAVE_KQUEUE)
	&eventloop_poller_kqueue,
#endif
#if defined(EVENTLOOP_HAVE_POLL)
	&eventloop_poller_poll,
#endif
	&eventloop_poller_select,
	NULL,
};

const eventloop_poller_ops *const *eventloop_native_pollers(void)
{
	return eventloop_pollers;
}
/* }}} */

/* {{{ Signals (process wide) */
#ifndef PHP_WIN32
# if defined(NSIG)
#  define EVENTLOOP_NSIG NSIG
# elif defined(_NSIG)
#  define EVENTLOOP_NSIG _NSIG
# else
#  define EVENTLOOP_NSIG 65
# endif

static volatile sig_atomic_t eventloop_signal_pending[EVENTLOOP_NSIG];
static uint32_t eventloop_signal_watchers[EVENTLOOP_NSIG];
static struct sigaction eventloop_signal_previous[EVENTLOOP_NSIG];
static int eventloop_signal_pipe[2] = {-1, -1};

# ifdef ZTS
static pthread_mutex_t eventloop_signal_lock = PTHREAD_MUTEX_INITIALIZER;
#  define EVENTLOOP_SIGNAL_LOCK()   pthread_mutex_lock(&eventloop_signal_lock)
#  define EVENTLOOP_SIGNAL_UNLOCK() pthread_mutex_unlock(&eventloop_signal_lock)
# else
#  define EVENTLOOP_SIGNAL_LOCK()
#  define EVENTLOOP_SIGNAL_UNLOCK()
# endif

static void eventloop_signal_handler(int signo)
{
	int saved_errno = errno;

	if (signo > 0 && signo < EVENTLOOP_NSIG) {
		eventloop_signal_pending[signo] = 1;
	}

	if (eventloop_signal_pipe[1] >= 0) {
		char byte = 0;
		ssize_t ignored = write(eventloop_signal_pipe[1], &byte, 1);
		(void)ignored;
	}

	errno = saved_errno;
}

static int eventloop_signal_pipe_open(void)
{
	int fds[2], i;

	if (eventloop_signal_pipe[0] >= 0) {
		return 0;
	}

	if (pipe(fds) != 0) {
		return errno;
	}

	for (i = 0; i < 2; i++) {
		fcntl(fds[i], F_SETFL, fcntl(fds[i], F_GETFL) | O_NONBLOCK);
		fcntl(fds[i], F_SETFD, FD_CLOEXEC);
	}

	eventloop_signal_pipe[0] = fds[0];
	eventloop_signal_pipe[1] = fds[1];
	return 0;
}

static void eventloop_signal_pipe_drain(void)
{
	char buf[64];

	while (read(eventloop_signal_pipe[0], buf, sizeof(buf)) > 0) {
		/* drain */
	}
}

static bool eventloop_signal_install(zend_long signo)
{
	int error = 0;

	if (signo < 1 || signo >= EVENTLOOP_NSIG) {
		eventloop_throw_unsupported_feature("Failed to register signal handler; Errno: %d; Invalid signal number %" ZEND_LONG_FMT_SPEC,
			EINVAL, signo);
		return false;
	}

	EVENTLOOP_SIGNAL_LOCK();

	if (eventloop_signal_watchers[signo] == 0) {
		struct sigaction sa;

		error = eventloop_signal_pipe_open();

		if (!error && sigaction((int)signo, NULL, &eventloop_signal_previous[signo]) != 0) {
			error = errno;
		}

		if (!error) {
			memset(&sa, 0, sizeof(sa));
			sa.sa_handler = eventloop_signal_handler;
			sigemptyset(&sa.sa_mask);
			sa.sa_flags = SA_RESTART;

			if (sigaction((int)signo, &sa, NULL) != 0) {
				error = errno;
			}
		}
	}

	if (!error) {
		eventloop_signal_watchers[signo]++;
	}

	EVENTLOOP_SIGNAL_UNLOCK();

	if (error) {
		eventloop_throw_unsupported_feature("Failed to register signal handler; Errno: %d; %s", error, strerror(error));
		return false;
	}

	return true;
}

static void eventloop_signal_uninstall(zend_long signo)
{
	EVENTLOOP_SIGNAL_LOCK();

	if (signo > 0 && signo < EVENTLOOP_NSIG && eventloop_signal_watchers[signo] > 0) {
		if (--eventloop_signal_watchers[signo] == 0) {
			/* Restore the handler that was installed before the first watcher. */
			sigaction((int)signo, &eventloop_signal_previous[signo], NULL);
			eventloop_signal_pending[signo] = 0;
		}
	}

	EVENTLOOP_SIGNAL_UNLOCK();
}
#endif

/* {{{ fork() detection
 * A forked child bumps eventloop_fork_generation (pthread_atfork() child
 * handler): drivers compare it with the generation they last saw, which
 * costs a load per tick. The child handler also gives the child its own
 * signal pipe, so that a signal raised in one process cannot wake, and be
 * drained by, the other; in ZTS it releases the signal lock, which the
 * prepare handler takes so that the child never inherits it held by another
 * thread. Without the handler (see eventloop_fork_minit()), the generation is
 * the process id. */
#ifndef PHP_WIN32
static uint32_t eventloop_fork_generation;
static bool eventloop_fork_hooked;

static void eventloop_signal_pipe_reopen(void)
{
	int fds[2], old_read = eventloop_signal_pipe[0], old_write = eventloop_signal_pipe[1], i;

	if (old_read < 0 || pipe(fds) != 0) {
		return; /* No pipe, or keep the inherited one. */
	}

	for (i = 0; i < 2; i++) {
		fcntl(fds[i], F_SETFL, fcntl(fds[i], F_GETFL) | O_NONBLOCK);
		fcntl(fds[i], F_SETFD, FD_CLOEXEC);
	}

	/* The write end first: the signal handler only uses that one. */
	eventloop_signal_pipe[1] = fds[1];
	eventloop_signal_pipe[0] = fds[0];
	close(old_read);
	close(old_write);
}

static void eventloop_fork_prepare(void)
{
	EVENTLOOP_SIGNAL_LOCK();
}

static void eventloop_fork_parent(void)
{
	EVENTLOOP_SIGNAL_UNLOCK();
}

/* Runs in the child, where only async-signal-safe functions may be called. */
static void eventloop_fork_child(void)
{
	eventloop_fork_generation++;
	eventloop_signal_pipe_reopen();
	EVENTLOOP_SIGNAL_UNLOCK();
}

void eventloop_fork_minit(void)
{
#if defined(COMPILE_DL_KINETIS_EVENTLOOP)
	/* pthread_atfork() handlers cannot be removed: keep the library mapped
	 * once PHP unloads it (dlclose() at module shutdown, e.g. Apache's
	 * graceful restart), or a later fork() would run unmapped code. */
	Dl_info info;

	if (!dladdr((void *)eventloop_fork_child, &info) || !info.dli_fname
		|| !dlopen(info.dli_fname, RTLD_LAZY | RTLD_NOLOAD | RTLD_NODELETE)) {
		return;
	}
#endif

	eventloop_fork_hooked = pthread_atfork(eventloop_fork_prepare, eventloop_fork_parent, eventloop_fork_child) == 0;
}

static zend_always_inline uint32_t eventloop_fork_generation_now(void)
{
	return EXPECTED(eventloop_fork_hooked) ? eventloop_fork_generation : (uint32_t)getpid();
}
#else
void eventloop_fork_minit(void)
{
}
#endif
/* }}} */

void eventloop_signals_shutdown(void)
{
#ifndef PHP_WIN32
	if (eventloop_signal_pipe[0] >= 0) {
		close(eventloop_signal_pipe[0]);
		close(eventloop_signal_pipe[1]);
		eventloop_signal_pipe[0] = eventloop_signal_pipe[1] = -1;
	}
#endif
}
/* }}} */

/* {{{ Per-driver state */
typedef struct _eventloop_fd_watch {
	php_socket_t fd;
	int kernel;         /* events registered with the poller */
	int ready;          /* events reported by the last wait */
	bool always_ready;  /* regular files and descriptors the poller refuses */
	bool dirty;
	bool force;         /* re-register even if the kernel mask matches */
	zend_long res_handle;
	HashTable readers;  /* id => eventloop_cb* */
	HashTable writers;  /* id => eventloop_cb* */
} eventloop_fd_watch;

typedef struct _eventloop_native {
	const eventloop_poller_ops *ops;
	void *poller;
	HashTable fds;          /* fd => eventloop_fd_watch* */
	HashTable dirty;        /* fd => eventloop_fd_watch* (not owned) */
	HashTable always_ready; /* fd => eventloop_fd_watch* (not owned) */
	HashTable signals;      /* signo => HashTable* of id => eventloop_cb* */
	uint32_t registered;    /* descriptors registered with the poller */
	bool pipe_registered;
	int pipe_fd;            /* signal pipe descriptor registered with the poller */
	uint32_t fork_generation;
	eventloop_fd_watch **ready;
	uint32_t ready_count;
	uint32_t ready_capacity;
	char *error;
} eventloop_native;

#define EVENTLOOP_NATIVE(d) ((eventloop_native *)(d)->backend_data)

static void eventloop_cb_ptr_dtor(zval *zv)
{
	eventloop_cb_release(Z_PTR_P(zv));
}

static void eventloop_fd_watch_dtor(zval *zv)
{
	eventloop_fd_watch *watch = Z_PTR_P(zv);

	zend_hash_destroy(&watch->readers);
	zend_hash_destroy(&watch->writers);
	efree(watch);
}

static void eventloop_signal_table_dtor(zval *zv)
{
	HashTable *ht = Z_PTR_P(zv);

	zend_hash_destroy(ht);
	efree(ht);
}

static zend_always_inline int eventloop_fd_watch_wanted(eventloop_fd_watch *watch)
{
	int events = 0;

	if (zend_hash_num_elements(&watch->readers) > 0) {
		events |= EVENTLOOP_EV_READ;
	}
	if (zend_hash_num_elements(&watch->writers) > 0) {
		events |= EVENTLOOP_EV_WRITE;
	}

	return events;
}

static void eventloop_native_mark_dirty(eventloop_native *n, eventloop_fd_watch *watch)
{
	if (!watch->dirty) {
		watch->dirty = true;
		zend_hash_index_update_ptr(&n->dirty, (zend_ulong)watch->fd, watch);
	}
}

const eventloop_poller_ops *eventloop_native_poller_from_env(void)
{
	const char *name = getenv("KINETIS_EVENTLOOP_NATIVE_BACKEND");
	int i;

	if (!name || !*name) {
		return NULL;
	}

	for (i = 0; eventloop_pollers[i]; i++) {
		if (strcmp(eventloop_pollers[i]->name, name) == 0) {
			return eventloop_pollers[i];
		}
	}

	return NULL;
}

static bool eventloop_native_init(eventloop_driver *d)
{
	eventloop_native *n = ecalloc(1, sizeof(eventloop_native));
	const eventloop_poller_ops *preferred = eventloop_native_poller_from_env();
	int i;

	zend_hash_init(&n->fds, 16, NULL, eventloop_fd_watch_dtor, 0);
	zend_hash_init(&n->dirty, 16, NULL, NULL, 0);
	zend_hash_init(&n->always_ready, 4, NULL, NULL, 0);
	zend_hash_init(&n->signals, 4, NULL, eventloop_signal_table_dtor, 0);

	d->backend_data = n;
#ifndef PHP_WIN32
	n->pipe_fd = -1;
	n->fork_generation = eventloop_fork_generation_now();
#endif

	if (preferred && (n->poller = preferred->create()) != NULL) {
		n->ops = preferred;
		return true;
	}

	for (i = 0; eventloop_pollers[i]; i++) {
		if ((n->poller = eventloop_pollers[i]->create()) != NULL) {
			n->ops = eventloop_pollers[i];
			return true;
		}
	}

	zend_throw_error(NULL, "No native I/O backend could be initialized: %s", strerror(errno));
	return false;
}

static void eventloop_native_free(eventloop_driver *d)
{
	eventloop_native *n = EVENTLOOP_NATIVE(d);

	if (!n) {
		return;
	}

#ifndef PHP_WIN32
	{
		zend_ulong signo;

		ZEND_HASH_FOREACH_NUM_KEY(&n->signals, signo) {
			eventloop_signal_uninstall((zend_long)signo);
		} ZEND_HASH_FOREACH_END();
	}
#endif

	if (n->poller) {
		n->ops->destroy(n->poller);
		n->poller = NULL;
	}

	zend_hash_destroy(&n->dirty);
	zend_hash_destroy(&n->always_ready);
	zend_hash_destroy(&n->fds);
	zend_hash_destroy(&n->signals);

	if (n->ready) {
		efree(n->ready);
	}

	efree(n);
	d->backend_data = NULL;
}

static zend_string *eventloop_native_backend_name(eventloop_driver *d)
{
	eventloop_native *n = EVENTLOOP_NATIVE(d);

	return zend_string_init(n->ops->name, strlen(n->ops->name), 0);
}
/* }}} */

/* {{{ Streams */
static bool eventloop_native_stream_fd(zval *stream_zv, php_socket_t *fd, zend_long *handle)
{
	php_stream *stream;

	ZVAL_DEREF(stream_zv);

	if (Z_TYPE_P(stream_zv) != IS_RESOURCE) {
		zend_throw_error(NULL, "Invalid stream: expected a stream resource, %s given", zend_zval_type_name(stream_zv));
		return false;
	}

	stream = (php_stream *)zend_fetch_resource2(Z_RES_P(stream_zv), NULL, php_file_le_stream(), php_file_le_pstream());
	if (!stream) {
		zend_throw_error(NULL, "Invalid stream resource: ensure all callbacks on closed stream resources are cancelled");
		return false;
	}

	if (php_stream_cast(stream, PHP_STREAM_AS_FD_FOR_SELECT | PHP_STREAM_CAST_INTERNAL, (void **)fd, 0) != SUCCESS
		|| *fd < 0) {
		zend_throw_error(NULL, "Cannot watch a stream of type %s: it cannot be represented as a file descriptor",
			stream->ops->label);
		return false;
	}

	*handle = Z_RES_HANDLE_P(stream_zv);
	return true;
}

static void eventloop_native_activate_stream(eventloop_driver *d, eventloop_cb *cb)
{
	eventloop_native *n = EVENTLOOP_NATIVE(d);
	eventloop_fd_watch *watch;
	php_socket_t fd;
	zend_long handle;

	if (!eventloop_native_stream_fd(&cb->stream, &fd, &handle)) {
		return;
	}

	watch = zend_hash_index_find_ptr(&n->fds, (zend_ulong)fd);
	if (!watch) {
		watch = ecalloc(1, sizeof(eventloop_fd_watch));
		watch->fd = fd;
		watch->res_handle = handle;
		zend_hash_init(&watch->readers, 2, NULL, eventloop_cb_ptr_dtor, 0);
		zend_hash_init(&watch->writers, 2, NULL, eventloop_cb_ptr_dtor, 0);
		zend_hash_index_add_new_ptr(&n->fds, (zend_ulong)fd, watch);

#ifndef PHP_WIN32
		/* Regular files are always readable and writable, as stream_select()
		 * reports them. epoll refuses them (EPERM), which eventloop_native_flush()
		 * turns into the same before the next wait: no fstat() needed there. */
# if defined(EVENTLOOP_HAVE_EPOLL)
		if (n->ops != &eventloop_poller_epoll)
# endif
		{
			struct stat st;
			if (fstat((int)fd, &st) == 0 && S_ISREG(st.st_mode)) {
				watch->always_ready = true;
				zend_hash_index_update_ptr(&n->always_ready, (zend_ulong)fd, watch);
			}
		}
#endif
	} else if (watch->res_handle != handle) {
		/* The descriptor may have been closed and reused by another stream. */
		watch->res_handle = handle;
		watch->force = true;
	}

	cb->fd = fd;
	eventloop_cb_addref(cb);
	zend_hash_update_ptr(cb->type == EVENTLOOP_CB_READABLE ? &watch->readers : &watch->writers, cb->id, cb);

	eventloop_native_mark_dirty(n, watch);
}

static void eventloop_native_deactivate_stream(eventloop_driver *d, eventloop_cb *cb)
{
	eventloop_native *n = EVENTLOOP_NATIVE(d);
	eventloop_fd_watch *watch;

	if (cb->fd < 0) {
		return;
	}

	watch = zend_hash_index_find_ptr(&n->fds, (zend_ulong)cb->fd);
	cb->fd = -1;

	if (!watch) {
		return;
	}

	zend_hash_del(cb->type == EVENTLOOP_CB_READABLE ? &watch->readers : &watch->writers, cb->id);
	eventloop_native_mark_dirty(n, watch);
}

#ifndef PHP_WIN32
static void eventloop_native_sync_pipe(eventloop_native *n);
#endif

/* In a forked child, pollers with kernel state (epoll, whose instance the
 * child would share with the parent; kqueue, which is not inherited) are
 * recreated empty: every descriptor the driver watches and the signal pipe
 * are registered again, without touching the parent's poller. Descriptors
 * closed meanwhile fail with EBADF in eventloop_native_flush(), as they would
 * without a fork. The child also has its own signal pipe (see
 * eventloop_fork_child()). */
static bool eventloop_native_after_fork(eventloop_native *n)
{
#ifndef PHP_WIN32
	uint32_t generation = eventloop_fork_generation_now();
	eventloop_fd_watch *watch;

	if (EXPECTED(n->fork_generation == generation)) {
		return true;
	}

	if (n->ops->after_fork) {
		int result = n->ops->after_fork(n->poller);

		if (result < 0) {
			zend_throw_error(NULL, "Failed to create a %s poller after fork(): %s", n->ops->name, strerror(errno));
			return false;
		}

		if (result > 0) {
			n->registered = 0;
			ZEND_HASH_FOREACH_PTR(&n->fds, watch) {
				if (watch->kernel) {
					watch->kernel = 0;
					eventloop_native_mark_dirty(n, watch);
				}
			} ZEND_HASH_FOREACH_END();
			n->pipe_registered = false;
			n->pipe_fd = -1;
		}
	}

	if (n->pipe_registered && n->pipe_fd != eventloop_signal_pipe[0]) {
		/* The inherited pipe, which the child closed. */
		n->ops->update(n->poller, n->pipe_fd, EVENTLOOP_EV_READ, 0);
		n->pipe_registered = false;
		n->pipe_fd = -1;
	}

	n->fork_generation = generation;
	eventloop_native_sync_pipe(n);
#else
	(void)n;
#endif

	return true;
}

/* Synchronizes interest changes with the poller before waiting. */
static bool eventloop_native_flush(eventloop_driver *d)
{
	eventloop_native *n = EVENTLOOP_NATIVE(d);
	eventloop_fd_watch *watch;
	bool ok = true;

	if (!eventloop_native_after_fork(n)) {
		return false;
	}

	if (zend_hash_num_elements(&n->dirty) == 0) {
		return true;
	}

	ZEND_HASH_FOREACH_PTR(&n->dirty, watch) {
		int wanted = eventloop_fd_watch_wanted(watch);

		watch->dirty = false;

		if (!watch->always_ready && ok && (wanted != watch->kernel || (watch->force && wanted))) {
			int old = watch->force ? 0 : watch->kernel;
			int error = n->ops->update(n->poller, watch->fd, old, wanted);

			watch->force = false;

			if (error == 0) {
				if (!watch->kernel && wanted) {
					n->registered++;
				} else if (watch->kernel && !wanted) {
					n->registered--;
				}
				watch->kernel = wanted;
			} else if (error == EPERM || error == EINVAL || error == ENOTSUP
#if defined(EOPNOTSUPP) && EOPNOTSUPP != ENOTSUP
				|| error == EOPNOTSUPP
#endif
				|| error == ENODEV) {
				/* Descriptors the poller refuses never block, e.g. /dev/null:
				 * treat them as always ready, as stream_select() does. */
				if (watch->kernel) {
					n->ops->update(n->poller, watch->fd, watch->kernel, 0);
					n->registered--;
					watch->kernel = 0;
				}
				watch->always_ready = true;
				zend_hash_index_update_ptr(&n->always_ready, (zend_ulong)watch->fd, watch);
			} else if (error == EBADF) {
				/* Closed descriptor: nothing can be reported for it. */
				if (watch->kernel) {
					n->registered--;
					watch->kernel = 0;
				}
			} else if (error == ERANGE) {
				zend_throw_error(NULL,
					"File descriptor %d exceeds FD_SETSIZE (%d) of the select() backend",
					(int)watch->fd, (int)FD_SETSIZE);
				ok = false;
			} else {
				zend_throw_error(NULL, "Failed to watch file descriptor %d: %s", (int)watch->fd, strerror(error));
				ok = false;
			}
		}

		if (eventloop_fd_watch_wanted(watch) == 0 && watch->kernel == 0) {
			if (watch->always_ready) {
				zend_hash_index_del(&n->always_ready, (zend_ulong)watch->fd);
			}
			zend_hash_index_del(&n->fds, (zend_ulong)watch->fd);
		}
	} ZEND_HASH_FOREACH_END();

	/* Re-initialize rather than zend_hash_clean() (O(table size)). */
	zend_hash_destroy(&n->dirty);
	zend_hash_init(&n->dirty, 16, NULL, NULL, 0);

	return ok;
}

static void eventloop_native_on_event(void *ctx, php_socket_t fd, int events)
{
	eventloop_driver *d = ctx;
	eventloop_native *n = EVENTLOOP_NATIVE(d);
	eventloop_fd_watch *watch;

#ifndef PHP_WIN32
	if (fd == eventloop_signal_pipe[0]) {
		eventloop_signal_pipe_drain();
		return;
	}
#endif

	watch = zend_hash_index_find_ptr(&n->fds, (zend_ulong)fd);
	if (!watch) {
		return;
	}

	if (!watch->ready) {
		if (n->ready_count >= n->ready_capacity) {
			n->ready_capacity = n->ready_capacity ? n->ready_capacity * 2 : 16;
			n->ready = safe_erealloc(n->ready, n->ready_capacity, sizeof(eventloop_fd_watch *), 0);
		}
		n->ready[n->ready_count++] = watch;
	}

	watch->ready |= events;
}

static void eventloop_native_enqueue_all(eventloop_driver *d, HashTable *ht)
{
	eventloop_cb *cb;

	ZEND_HASH_FOREACH_PTR(ht, cb) {
		eventloop_driver_enqueue_callback(d, cb);
	} ZEND_HASH_FOREACH_END();
}
/* }}} */

/* {{{ Signals */
#ifndef PHP_WIN32
static void eventloop_native_sync_pipe(eventloop_native *n)
{
	bool wanted = zend_hash_num_elements(&n->signals) > 0;

	int fd;

	if (wanted == n->pipe_registered || (wanted && eventloop_signal_pipe[0] < 0)) {
		return;
	}

	fd = wanted ? eventloop_signal_pipe[0] : n->pipe_fd;
	if (n->ops->update(n->poller, fd, wanted ? 0 : EVENTLOOP_EV_READ, wanted ? EVENTLOOP_EV_READ : 0) == 0
		|| !wanted) {
		n->pipe_registered = wanted;
		n->pipe_fd = wanted ? fd : -1;
	}
}

/* Registers or removes the signal pipe, on a poller of the current process. */
static void eventloop_native_update_pipe(eventloop_native *n)
{
	if (eventloop_native_after_fork(n)) {
		eventloop_native_sync_pipe(n);
	}
}

static void eventloop_native_activate_signal(eventloop_driver *d, eventloop_cb *cb)
{
	eventloop_native *n = EVENTLOOP_NATIVE(d);
	HashTable *callbacks = zend_hash_index_find_ptr(&n->signals, (zend_ulong)cb->signal);

	if (!callbacks) {
		if (!eventloop_signal_install(cb->signal)) {
			return;
		}
		callbacks = emalloc(sizeof(HashTable));
		zend_hash_init(callbacks, 2, NULL, eventloop_cb_ptr_dtor, 0);
		zend_hash_index_add_new_ptr(&n->signals, (zend_ulong)cb->signal, callbacks);
		eventloop_native_update_pipe(n);
	}

	eventloop_cb_addref(cb);
	zend_hash_update_ptr(callbacks, cb->id, cb);
}

static void eventloop_native_deactivate_signal(eventloop_driver *d, eventloop_cb *cb)
{
	eventloop_native *n = EVENTLOOP_NATIVE(d);
	HashTable *callbacks = zend_hash_index_find_ptr(&n->signals, (zend_ulong)cb->signal);

	if (!callbacks) {
		return;
	}

	zend_hash_del(callbacks, cb->id);

	if (zend_hash_num_elements(callbacks) == 0) {
		zend_hash_index_del(&n->signals, (zend_ulong)cb->signal);
		eventloop_signal_uninstall(cb->signal);
		eventloop_native_update_pipe(n);
	}
}

static bool eventloop_native_dispatch_signals(eventloop_driver *d)
{
	eventloop_native *n = EVENTLOOP_NATIVE(d);
	zend_ulong signo;
	HashTable *callbacks;
	bool dispatched = false;

	ZEND_HASH_FOREACH_NUM_KEY_PTR(&n->signals, signo, callbacks) {
		if (signo < EVENTLOOP_NSIG && eventloop_signal_pending[signo]) {
			eventloop_signal_pending[signo] = 0;
			eventloop_native_enqueue_all(d, callbacks);
			dispatched = true;
		}
	} ZEND_HASH_FOREACH_END();

	return dispatched;
}
#endif
/* }}} */

/* {{{ Backend operations */
static void eventloop_native_activate(eventloop_driver *d, eventloop_cb *cb)
{
	switch (cb->type) {
		case EVENTLOOP_CB_READABLE:
		case EVENTLOOP_CB_WRITABLE:
			eventloop_native_activate_stream(d, cb);
			break;
		case EVENTLOOP_CB_DELAY:
		case EVENTLOOP_CB_REPEAT:
			eventloop_timer_queue_insert(&d->timers, cb);
			break;
		case EVENTLOOP_CB_SIGNAL:
#ifndef PHP_WIN32
			eventloop_native_activate_signal(d, cb);
#else
			eventloop_throw_unsupported_feature("Signal handling is not supported on Windows");
#endif
			break;
		default:
			zend_throw_error(NULL, "Unknown callback type");
			break;
	}
}

static void eventloop_native_deactivate(eventloop_driver *d, eventloop_cb *cb)
{
	switch (cb->type) {
		case EVENTLOOP_CB_READABLE:
		case EVENTLOOP_CB_WRITABLE:
			eventloop_native_deactivate_stream(d, cb);
			break;
		case EVENTLOOP_CB_DELAY:
		case EVENTLOOP_CB_REPEAT:
			eventloop_timer_queue_remove(&d->timers, cb);
			break;
		case EVENTLOOP_CB_SIGNAL:
#ifndef PHP_WIN32
			eventloop_native_deactivate_signal(d, cb);
#endif
			break;
		default:
			break;
	}
}

static int eventloop_native_timeout_ms(double timeout)
{
	double ms;

	if (timeout < 0) {
		return -1;
	}

	if (timeout == 0) {
		return 0;
	}

	ms = ceil(timeout * 1000.0);
	if (!(ms < (double)INT_MAX)) {
		return INT_MAX;
	}

	return ms < 1 ? 1 : (int)ms;
}

static void eventloop_native_dispatch(eventloop_driver *d, bool blocking)
{
	eventloop_native *n = EVENTLOOP_NATIVE(d);
	double timeout = 0.0;
	uint32_t i;
	eventloop_cb *cb;

#ifndef PHP_WIN32
	if (eventloop_native_dispatch_signals(d)) {
		blocking = false;
	}
#endif

	if (!eventloop_native_flush(d)) {
		return;
	}

	if (blocking && !eventloop_driver_get_timeout(d, &timeout)) {
		timeout = -1.0;
	}

	if (zend_hash_num_elements(&n->always_ready) > 0) {
		timeout = 0.0;
	}

	n->ready_count = 0;

	if (timeout != 0.0 || n->registered > 0 || n->pipe_registered) {
		int result = n->ops->wait(n->poller, eventloop_native_timeout_ms(timeout), eventloop_native_on_event, d);

		if (result < 0 && errno != EINTR) {
			int error = errno;

			for (i = 0; i < n->ready_count; i++) {
				n->ready[i]->ready = 0;
			}
			n->ready_count = 0;

			if (error == EBADF) {
				zend_throw_error(NULL, "%s() failed: ensure all callbacks on closed stream resources are cancelled",
					n->ops->name);
			} else {
				zend_throw_error(NULL, "%s() failed: %s", n->ops->name, strerror(error));
			}
			return;
		}
	}

	/* Readable streams first, then writable streams, as stream_select() reports them. */
	for (i = 0; i < n->ready_count; i++) {
		eventloop_fd_watch *watch = n->ready[i];
		if (watch->ready & EVENTLOOP_EV_READ) {
			eventloop_native_enqueue_all(d, &watch->readers);
		}
	}
	{
		eventloop_fd_watch *watch;
		ZEND_HASH_FOREACH_PTR(&n->always_ready, watch) {
			if (!watch->ready) {
				eventloop_native_enqueue_all(d, &watch->readers);
			}
		} ZEND_HASH_FOREACH_END();
	}

	for (i = 0; i < n->ready_count; i++) {
		eventloop_fd_watch *watch = n->ready[i];
		if (watch->ready & EVENTLOOP_EV_WRITE) {
			eventloop_native_enqueue_all(d, &watch->writers);
		}
		watch->ready = 0;
	}
	{
		eventloop_fd_watch *watch;
		ZEND_HASH_FOREACH_PTR(&n->always_ready, watch) {
			eventloop_native_enqueue_all(d, &watch->writers);
		} ZEND_HASH_FOREACH_END();
	}

	n->ready_count = 0;

	/* The clock is read only when a timer can expire: most dispatches run
	 * without timers, and then extracting none needs no time. */
	if (d->timers.size > 0) {
		double now = eventloop_now();

		while ((cb = eventloop_timer_queue_extract(&d->timers, now)) != NULL) {
			eventloop_driver_enqueue_callback(d, cb);
			eventloop_cb_release(cb);
		}
	}
}

const eventloop_backend eventloop_native_backend = {
	"native",
	eventloop_native_init,
	NULL,
	eventloop_native_free,
	eventloop_native_activate,
	eventloop_native_deactivate,
	eventloop_native_dispatch,
	NULL,
	eventloop_native_backend_name,
};
/* }}} */
