/*
 * Copyright (c) 2026 Alon Noy
 */

#ifndef PHP_KINETIS_EVENTLOOP_H
# define PHP_KINETIS_EVENTLOOP_H

/* Every source file includes this header first, and it is the only one that
 * reads configure's results: a phpize build writes them (EVENTLOOP_HAVE_EPOLL,
 * ...) to the extension's config.h, a build inside php-src to
 * main/php_config.h, which php.h includes. */
# if defined(HAVE_CONFIG_H)
#  include "config.h"
# endif

/* What the declarations below need; source files include the rest. */
# include "php.h"
# include "php_network.h"
# include "zend_closures.h"
# include "zend_exceptions.h"
# include "zend_fibers.h"
# include "zend_hrtime.h"

/* The loop switches fibers through zend_fiber_start(), zend_fiber_resume() and
 * zend_fiber_suspend(), which the engine exports from PHP 8.4 on. config.m4
 * rejects older versions; this guard catches builds that bypass it. */
# if PHP_VERSION_ID < 80400
#  error "ext-kinetis_eventloop requires PHP 8.4 or newer."
# endif

# define PHP_KINETIS_EVENTLOOP_VERSION "1.0.0-rc1"

/* Version of revolt/event-loop whose public API this extension implements. */
# define PHP_KINETIS_EVENTLOOP_API_VERSION "1.1.0"

extern zend_module_entry kinetis_eventloop_module_entry;
# define phpext_kinetis_eventloop_ptr &kinetis_eventloop_module_entry

# if defined(ZTS) && defined(COMPILE_DL_KINETIS_EVENTLOOP)
ZEND_TSRMLS_CACHE_EXTERN()
# endif

/* {{{ Class entries */
extern zend_class_entry *eventloop_event_loop_ce;
extern zend_class_entry *eventloop_driver_ce;
extern zend_class_entry *eventloop_suspension_ce;
extern zend_class_entry *eventloop_callback_type_ce;
extern zend_class_entry *eventloop_invalid_callback_error_ce;
extern zend_class_entry *eventloop_uncaught_throwable_ce;
extern zend_class_entry *eventloop_unsupported_feature_ce;
extern zend_class_entry *eventloop_fiber_local_ce;
extern zend_class_entry *eventloop_driver_factory_ce;
extern zend_class_entry *eventloop_abstract_driver_ce;
extern zend_class_entry *eventloop_driver_suspension_ce;
extern zend_class_entry *eventloop_callback_fiber_ce;
extern zend_class_entry *eventloop_native_driver_ce;
extern zend_class_entry *eventloop_stream_select_driver_ce;
extern zend_class_entry *eventloop_ev_driver_ce;
extern zend_class_entry *eventloop_event_driver_ce;
extern zend_class_entry *eventloop_uv_driver_ce;
extern zend_class_entry *eventloop_io_poll_driver_ce;
extern zend_class_entry *eventloop_tracing_driver_ce;

/* Core classes whose class entries are not exported by the engine */
extern zend_class_entry *eventloop_weakmap_ce;
extern zend_class_entry *eventloop_fiber_error_ce;
/* }}} */

/* {{{ Callbacks */
typedef enum {
	EVENTLOOP_CB_DEFER    = 0,
	EVENTLOOP_CB_DELAY    = 1,
	EVENTLOOP_CB_REPEAT   = 2,
	EVENTLOOP_CB_READABLE = 3,
	EVENTLOOP_CB_WRITABLE = 4,
	EVENTLOOP_CB_SIGNAL   = 5,
} eventloop_cb_type;

# define EVENTLOOP_CB_IS_TIMER(cb)  ((cb)->type == EVENTLOOP_CB_DELAY || (cb)->type == EVENTLOOP_CB_REPEAT)
# define EVENTLOOP_CB_IS_STREAM(cb) ((cb)->type == EVENTLOOP_CB_READABLE || (cb)->type == EVENTLOOP_CB_WRITABLE)

/* Mirrors Kinetis\EventLoop\Internal\DriverCallback and its subclasses.
 * Reference counted: the callback table, the enable queues, the callback
 * queue, the timer queue and the backends each hold one reference. */
typedef struct _eventloop_cb {
	uint32_t refcount;
	uint32_t gc_epoch;
	uint8_t type;
	bool invokable;
	bool enabled;
	bool referenced;
	zend_string *id;
	zval closure;
	/* Timers */
	double interval;
	double expiration;
	uint32_t heap_index;
	/* Streams */
	zval stream;
	php_socket_t fd;
	/* Signals */
	zend_long signal;
} eventloop_cb;

void eventloop_cb_addref(eventloop_cb *cb);
void eventloop_cb_release(eventloop_cb *cb);
/* }}} */

/* {{{ Timer queue: port of Kinetis\EventLoop\Internal\TimerQueue */
typedef struct _eventloop_timer_queue {
	eventloop_cb **data;
	uint32_t size;
	uint32_t capacity;
} eventloop_timer_queue;

void eventloop_timer_queue_init(eventloop_timer_queue *q);
void eventloop_timer_queue_destroy(eventloop_timer_queue *q);
bool eventloop_timer_queue_insert(eventloop_timer_queue *q, eventloop_cb *cb);
void eventloop_timer_queue_remove(eventloop_timer_queue *q, eventloop_cb *cb);
eventloop_cb *eventloop_timer_queue_extract(eventloop_timer_queue *q, double now);
bool eventloop_timer_queue_peek(const eventloop_timer_queue *q, double *expiration);
void eventloop_timer_queue_gc(eventloop_timer_queue *q, zend_get_gc_buffer *buf, uint32_t epoch);
/* }}} */

/* {{{ Microtasks */
typedef enum {
	EVENTLOOP_MT_CLOSURE = 0, /* EventLoop::queue($closure, ...$args) */
	EVENTLOOP_MT_RESUME,      /* DriverSuspension::resume() of a fiber suspension */
} eventloop_microtask_kind;

/* Both zvals are owned by the queue, reported to the cycle collector and
 * released with it, whatever the kind. */
typedef struct _eventloop_microtask {
	zval closure; /* EVENTLOOP_MT_CLOSURE: the Closure; EVENTLOOP_MT_RESUME: the Fiber */
	zval args;    /* EVENTLOOP_MT_CLOSURE: array or UNDEF; EVENTLOOP_MT_RESUME: the value */
	eventloop_microtask_kind kind;
} eventloop_microtask;
/* }}} */

typedef struct _eventloop_driver eventloop_driver;

/* {{{ Driver backend: the abstract methods of AbstractDriver */
typedef struct _eventloop_backend {
	const char *name;
	/* Called from the constructor; returns false with an exception on failure. */
	bool (*init)(eventloop_driver *d);
	/* Called when the object is destroyed (__destruct). May call PHP code. */
	void (*destruct)(eventloop_driver *d);
	/* Called when the object is freed. Must not call PHP code. */
	void (*free)(eventloop_driver *d);
	void (*activate)(eventloop_driver *d, eventloop_cb *cb);
	void (*deactivate)(eventloop_driver *d, eventloop_cb *cb);
	void (*dispatch)(eventloop_driver *d, bool blocking);
	void (*get_gc)(eventloop_driver *d, zend_get_gc_buffer *buf);
	zend_string *(*backend_name)(eventloop_driver *d);
} eventloop_backend;
/* }}} */

/* {{{ Driver object (AbstractDriver and its subclasses) */
struct _eventloop_driver {
	const eventloop_backend *backend;
	void *backend_data;

	HashTable callbacks;          /* id => eventloop_cb* */
	HashTable enable_queue;       /* id => eventloop_cb* */
	HashTable enable_defer_queue; /* id => eventloop_cb* */

	eventloop_cb **callback_queue;
	uint32_t cbq_head;
	uint32_t cbq_count;
	uint32_t cbq_capacity;

	eventloop_microtask *microtasks;
	uint32_t mtq_head;
	uint32_t mtq_count;
	uint32_t mtq_capacity;

	eventloop_timer_queue timers;

	zend_string *next_id;

	zval callback_fiber;
	/* Callback fibers that ended the callback they were lost to while no PHP
	 * code could tell them from terminated ones, kept to become the next
	 * callback fiber instead of a new Fiber (see eventloop_callback_fiber_park()). */
	zval *spare_fibers;
	uint32_t spare_count;
	uint32_t spare_capacity;
	zval error_handler;   /* NULL or Closure */
	/* $interrupt: UNDEF, or what {main} is resumed with (interrupt_throw:
	 * the exception it throws) the next time the loop returns to it. */
	zval interrupt;
	zval marker;          /* internalSuspensionMarker */
	zval main_key;        /* key used for {main} in suspensions */

	/* The loop, run in place (see eventloop_loop_continue()): where it goes on
	 * (a eventloop_loop_phase), tick()'s $blocking while its invokeCallbacks()
	 * runs, and whether it is executing on the current stack. */
	uint8_t phase;
	bool tick_blocking;
	bool in_loop;
	bool interrupt_throw;

	bool idle;
	bool stopped;
	bool initialized;
	uint32_t gc_epoch;

	/* $suspensions: fiber (or main_key) => DriverSuspension, both weak.
	 * An engine weak table (zend_weakrefs_hash_add/del) holding IS_PTR
	 * values: the engine removes an entry when its key object is freed, a
	 * suspension removes its own when it is freed.
	 * The cycle collector never looks past such a table: on 8.4 it registers
	 * with the WeakMap tag, but the collector only follows an entry (and the
	 * zend_weakmap it would derive from the table) when the entry's value is
	 * refcounted, which IS_PTR never is; 8.5 tags these tables
	 * ZEND_WEAKREF_TAG_BARE_HT, which the collector skips. Placing the table
	 * right before std, as zend_weakmap lays out {HashTable ht; zend_object
	 * std;}, is only a defensive extra: should a collector ever derive that
	 * object, it finds the driver. */
	HashTable suspensions;
	zend_object std;
};

static zend_always_inline eventloop_driver *eventloop_driver_from_obj(zend_object *obj)
{
	return (eventloop_driver *)((char *)obj - offsetof(eventloop_driver, std));
}

extern zend_object_handlers eventloop_driver_handlers;

/* Returns the native driver behind a zval, or NULL for any other Driver. */
static zend_always_inline eventloop_driver *eventloop_driver_native(zval *zv)
{
	if (Z_TYPE_P(zv) == IS_OBJECT && Z_OBJ_P(zv)->handlers == &eventloop_driver_handlers) {
		eventloop_driver *d = eventloop_driver_from_obj(Z_OBJ_P(zv));
		return d->initialized ? d : NULL;
	}
	return NULL;
}

/* Driver operations (shared by the facade and the methods) */
void eventloop_driver_run(eventloop_driver *d);
void eventloop_driver_stop(eventloop_driver *d);
bool eventloop_driver_is_running(eventloop_driver *d);
void eventloop_driver_queue(eventloop_driver *d, zval *closure, uint32_t argc, zval *args);
/* Queues the resumption of a suspended fiber with value (DriverSuspension::resume()). */
void eventloop_driver_queue_resume(eventloop_driver *d, zend_object *fiber, zval *value);
zend_string *eventloop_driver_defer(eventloop_driver *d, zval *closure);
zend_string *eventloop_driver_delay(eventloop_driver *d, double delay, zval *closure, bool repeat);
zend_string *eventloop_driver_on_stream(eventloop_driver *d, zval *stream, zval *closure, eventloop_cb_type type);
zend_string *eventloop_driver_on_signal(eventloop_driver *d, zend_long signal, zval *closure);
bool eventloop_driver_enable(eventloop_driver *d, zend_string *id);
void eventloop_driver_disable(eventloop_driver *d, zend_string *id);
void eventloop_driver_cancel(eventloop_driver *d, zend_string *id);
bool eventloop_driver_reference(eventloop_driver *d, zend_string *id);
void eventloop_driver_unreference(eventloop_driver *d, zend_string *id);
void eventloop_driver_get_suspension(eventloop_driver *d, zval *return_value);
void eventloop_driver_set_error_handler(eventloop_driver *d, zend_object *handler);
void eventloop_driver_get_identifiers(eventloop_driver *d, zval *return_value);
eventloop_cb *eventloop_driver_find_or_throw(eventloop_driver *d, zend_string *id);

/* For backends */
void eventloop_driver_enqueue_callback(eventloop_driver *d, eventloop_cb *cb);
/* The loop's clock: monotonic seconds, from the same source as hrtime(true),
 * which userland Revolt reads. Called on every tick. */
# if !ZEND_HRTIME_AVAILABLE
#  error "ext-kinetis_eventloop needs a monotonic clock (zend_hrtime())"
# endif
static zend_always_inline double eventloop_now(void)
{
	return (double)zend_hrtime() / (double)ZEND_NANO_IN_SEC;
}
bool eventloop_driver_get_timeout(eventloop_driver *d, double *timeout);

/* Create a driver instance with the given backend (used by DriverFactory/setDriver). */
bool eventloop_driver_create(zval *out, zend_class_entry *ce);
bool eventloop_driver_create_gc_dummy(zval *out);

extern const eventloop_backend eventloop_native_backend;
extern const eventloop_backend eventloop_stream_select_backend;
extern const eventloop_backend eventloop_gc_dummy_backend;
/* }}} */

/* {{{ Native I/O pollers (the backend_*.c files) */
# define EVENTLOOP_EV_READ  1
# define EVENTLOOP_EV_WRITE 2

typedef void (*eventloop_poller_event_cb)(void *ctx, php_socket_t fd, int events);

typedef struct _eventloop_poller_ops {
	const char *name;
	void *(*create)(void);
	void (*destroy)(void *poller);
	/* Returns 0 on success, otherwise an errno value. */
	int (*update)(void *poller, php_socket_t fd, int old_events, int new_events);
	/* timeout_ms < 0 waits indefinitely. Returns -1 with errno on failure. */
	int (*wait)(void *poller, int timeout_ms, eventloop_poller_event_cb cb, void *ctx);
	/* NULL if the poller has no kernel state (poll, select). Called once a
	 * fork() was detected: returns 0 if the poller belongs to the current
	 * process, 1 if it was recreated empty in a forked child (epoll, kqueue),
	 * or -1 with errno on failure. */
	int (*after_fork)(void *poller);
} eventloop_poller_ops;

/* One per backend_*.c file: select is always built, the others where
 * configure defined their EVENTLOOP_HAVE_* macro. */
extern const eventloop_poller_ops eventloop_poller_select;
# if defined(EVENTLOOP_HAVE_POLL)
extern const eventloop_poller_ops eventloop_poller_poll;
# endif
# if defined(EVENTLOOP_HAVE_EPOLL)
extern const eventloop_poller_ops eventloop_poller_epoll;
# endif
# if defined(EVENTLOOP_HAVE_KQUEUE)
extern const eventloop_poller_ops eventloop_poller_kqueue;
# endif
/* The pollers built in, in order of preference (select last), NULL
 * terminated. A NativeDriver uses the first one whose create() succeeds,
 * trying first the one KINETIS_EVENTLOOP_NATIVE_BACKEND names, which
 * eventloop_native_poller_from_env() returns (NULL if it names none). */
const eventloop_poller_ops *const *eventloop_native_pollers(void);
const eventloop_poller_ops *eventloop_native_poller_from_env(void);
/* }}} */

/* {{{ Helpers (kinetis_eventloop.c) */
extern zend_function *eventloop_fiber_throw_fn;

static zend_always_inline zend_fiber *eventloop_fiber_from_zv(zval *zv)
{
	return (zend_fiber *)Z_OBJ_P(zv);
}

static zend_always_inline bool eventloop_fiber_is_suspended(zval *zv)
{
	zend_fiber *f = eventloop_fiber_from_zv(zv);
	return f->context.status == ZEND_FIBER_STATUS_SUSPENDED && f->caller == NULL;
}

static zend_always_inline bool eventloop_fiber_is_terminated(zval *zv)
{
	return eventloop_fiber_from_zv(zv)->context.status == ZEND_FIBER_STATUS_DEAD;
}

static zend_always_inline zend_object *eventloop_current_fiber(void)
{
	return EG(active_fiber) ? &EG(active_fiber)->std : NULL;
}

/* Creates a new Fiber running the given callable. */
bool eventloop_fiber_create(zval *out, zval *callable);
/* $fiber->start(...$argv), Fiber::suspend($value) and $fiber->resume($value)
 * through zend_fiber_start/suspend/resume(), after the checks the Fiber
 * methods make (same FiberError messages). retval is set to the value the
 * fiber suspends or returns with, or UNDEF with an exception. value may be
 * NULL (null). eventloop_fiber_start() returns false if the fiber could not
 * start. */
bool eventloop_fiber_start(zend_object *fiber, uint32_t argc, zval *argv, zval *retval);
void eventloop_fiber_suspend(zval *value, zval *retval);
void eventloop_fiber_resume(zend_object *fiber, zval *value, zval *retval);

/* Closure bound to $this for a method of ce. */
void eventloop_method_closure(zval *out, zend_class_entry *ce, const char *name, zend_object *this_obj);
/* A fake closure of Internal\CallbackFiber::<method> bound to a new context
 * owning owner, closure and value (each optional) (eventloop_driver.c). */
/* What an Internal\CallbackFiber context was made for, and so which of its
 * private methods may run on it. */
typedef enum {
	EVENTLOOP_CONTEXT_NONE = 0,
	EVENTLOOP_CONTEXT_CALLBACK_FIBER,     /* run(): owner is a eventloop_driver */
	EVENTLOOP_CONTEXT_ERROR_HANDLER,      /* runErrorHandler(): owner is a eventloop_driver */
	EVENTLOOP_CONTEXT_TRACING_WRAPPER,    /* invokeWrapped(): owner is a TracingDriver */
	EVENTLOOP_CONTEXT_STREAM_SELECT_ERROR /* handleStreamSelectError(): owner is a StreamSelectDriver */
} eventloop_context_kind;

void eventloop_context_closure(zval *out, eventloop_context_kind kind, zend_object *owner, zval *closure, zval *value);
/* The owner of a context of that kind, or NULL with an Error thrown. */
zend_object *eventloop_context_owner(zend_object *context, eventloop_context_kind kind, const char *method);
/* TracingDriver::cancel() of the callback id, as its wrapper calls it (eventloop_tracing.c). */
void eventloop_tracing_cancel_callback(zend_object *tracing, zend_string *id);

/* Calls a function by name. */
bool eventloop_call_function(const char *name, size_t name_len, zval *retval, uint32_t argc, zval *argv);
/* Calls a method on an object by name. */
bool eventloop_call_method(zend_object *obj, const char *name, size_t name_len, zval *retval, uint32_t argc, zval *argv);
/* Calls a callable with arguments; returns false if it could not be called. */
bool eventloop_call_closure(zval *closure, zval *retval, uint32_t argc, zval *argv);
#if PHP_VERSION_ID >= 80600
/* The $this zend_call_function() pins while eventloop_call_closure() calls closure. */
zend_object *eventloop_closure_pinned_this(zval *closure);
#endif
/* Whether eventloop_call_closure_consuming() may be used for these arguments. */
bool eventloop_closure_can_consume_args(zval *closure, uint32_t argc, zval *argv);
/* Calls the closure handing the (owned) arguments over to the call frame,
 * like `$closure(...$args, ...($args = []))`: the caller must not release
 * them afterwards, nor report them to the cycle collector during the call. */
void eventloop_call_closure_consuming(zval *closure, zval *retval, uint32_t argc, zval *argv);

/* ClosureHelper::getDescription() */
zend_string *eventloop_closure_description(zval *closure);

/* Methods accept and ignore extra arguments, like userland PHP functions
 * (and therefore revolt/event-loop) do: e.g. $suspension->resume(...) or
 * $driver->stop(...) are commonly used as callbacks receiving the callback
 * identifier. */
# define EVENTLOOP_PARSE_PARAMETERS_NONE() ((void)0)

/* The arguments of the methods that register a callback (EventLoop, the
 * drivers, TracingDriver), whose shape the callback type gives:
 *   defer(Closure)
 *   delay(float, Closure), repeat(float, Closure)
 *   onReadable(mixed, Closure), onWritable(mixed, Closure)
 *   onSignal(int, Closure)
 * Parsed with the engine's ZPP, which names the method being called in its
 * errors. Inlined: type is a constant at every call site. */
typedef struct {
	zval *closure;
	union {
		double seconds;   /* delay, repeat */
		zval *stream;     /* onReadable, onWritable */
		zend_long signal; /* onSignal */
	} subject;
} eventloop_cb_args;

static zend_always_inline bool eventloop_cb_args_parse(zend_execute_data *execute_data, eventloop_cb_type type, eventloop_cb_args *out)
{
	ZEND_PARSE_PARAMETERS_START(type == EVENTLOOP_CB_DEFER ? 1 : 2, -1)
		if (type == EVENTLOOP_CB_DELAY || type == EVENTLOOP_CB_REPEAT) {
			Z_PARAM_DOUBLE(out->subject.seconds)
		} else if (type == EVENTLOOP_CB_READABLE || type == EVENTLOOP_CB_WRITABLE) {
			Z_PARAM_ZVAL(out->subject.stream)
		} else if (type == EVENTLOOP_CB_SIGNAL) {
			Z_PARAM_LONG(out->subject.signal)
		}
		Z_PARAM_OBJECT_OF_CLASS(out->closure, zend_ce_closure)
	ZEND_PARSE_PARAMETERS_END_EX(return false);

	return true;
}

/* EVENTLOOP_CB_ARGS(args, type): parses into args, or returns from the method. */
# define EVENTLOOP_CB_ARGS(args, type) \
	eventloop_cb_args args; \
	if (UNEXPECTED(!eventloop_cb_args_parse(execute_data, (type), &args))) { \
		RETURN_THROWS(); \
	}

/* Whether the pending exception must propagate (exit or fiber destruction). */
static zend_always_inline bool eventloop_exception_is_unwind(void)
{
	return EG(exception) && (zend_is_unwind_exit(EG(exception)) || zend_is_graceful_exit(EG(exception)));
}

/* Takes the pending exception: returns it (owned) and clears EG(exception). */
zend_object *eventloop_take_exception(void);

void eventloop_throw_invalid_identifier(zend_string *id);
void eventloop_invalid_callback_error_non_null_return(zval *out, zend_string *id, zval *closure);
void eventloop_uncaught_throwable_create(zval *out, bool error_handler, zval *closure, zend_object *previous);
void eventloop_throw_unsupported_feature(const char *format, ...) ZEND_ATTRIBUTE_FORMAT(printf, 1, 2);

zval *eventloop_callback_type_case(eventloop_cb_type type);

void eventloop_fiber_local_clear(void);

/* Formats a debug_backtrace() array the way Revolt does. */
zend_string *eventloop_format_stacktrace(zval *trace, bool require_line);
zend_string *eventloop_current_stacktrace(void);

/* WeakMap helpers */
zval *eventloop_weakmap_get(zval *map, zend_object *key, zval *rv);
void eventloop_weakmap_set(zval *map, zend_object *key, zval *value);
void eventloop_weakmap_unset(zval *map, zend_object *key);

/* Facade */
zval *eventloop_event_loop_driver_slot(void);
bool eventloop_event_loop_get_driver(zval **driver);
/* }}} */

/* {{{ Signals shared by native drivers (eventloop_native.c) */
void eventloop_signals_shutdown(void);
/* Installs the fork() detection of eventloop_native.c (MINIT). */
void eventloop_fork_minit(void);
/* }}} */

void eventloop_driver_minit(void);
void eventloop_suspension_minit(void);
void eventloop_tracing_minit(void);
/* Creates the current fiber's suspension, registered under key (the fiber or main_key). */
void eventloop_suspension_create(zval *out, eventloop_driver *d, zend_object *key);
/* Destructor of the driver's suspensions table, and its cleanup when the driver is freed. */
void eventloop_suspension_registry_dtor(zval *zv);
void eventloop_suspension_registry_clear(eventloop_driver *d);

#endif	/* PHP_KINETIS_EVENTLOOP_H */
