/*
 * Copyright (c) 2026 Alon Noy
 *
 * Kinetis\EventLoop\Internal\AbstractDriver.
 *
 * A port of revolt/event-loop's AbstractDriver: callbacks are activated at
 * the start of the next tick, the loop runs in place on {main}'s stack (see
 * eventloop_loop_continue(); Revolt runs it in its own fiber), callbacks and
 * microtasks run in a separate callback fiber that is replaced whenever a
 * callback suspends it, and uncaught exceptions interrupt the loop so they
 * surface from run() or Suspension::suspend() wrapped in UncaughtThrowable.
 * The I/O, timer and signal specific parts (activate/deactivate/dispatch)
 * are provided by a backend.
 */

#include "php_kinetis_eventloop.h"

#include <math.h>

#include "zend_weakrefs.h"

zend_object_handlers eventloop_driver_handlers;

/* Where the loop goes on when it is entered again: the points at which
 * Revolt's loop fiber suspends or starts (see eventloop_loop_continue()). */
typedef enum {
	EVENTLOOP_PHASE_IDLE = 0,    /* not running (Revolt: no loop fiber, or a terminated one) */
	EVENTLOOP_PHASE_FIRST,       /* invokeCallbacks() before the first tick */
	EVENTLOOP_PHASE_TOP,         /* the top of while (!$this->stopped) */
	EVENTLOOP_PHASE_TOP_RESUMED, /* the same, after its interrupt returned to {main} */
	EVENTLOOP_PHASE_TICK_INVOKE, /* invokeCallbacks() inside tick(), before dispatch($blocking) */
	EVENTLOOP_PHASE_AFTER_TICK,  /* invokeCallbacks() after tick() */
} eventloop_loop_phase;

/* How the loop gave control back. */
typedef enum {
	EVENTLOOP_STEP_DONE,      /* empty or stopped (Revolt: the loop fiber terminated) */
	EVENTLOOP_STEP_INTERRUPT, /* {main} must take d->interrupt (Revolt: it suspended with it) */
	EVENTLOOP_STEP_EXCEPTION, /* an exception is pending (Revolt: it terminated with one) */
} eventloop_loop_step;

#define EVENTLOOP_QUEUE_INITIAL_CAPACITY 16
/* A ring that grew beyond this is freed once drained: a burst of callbacks
 * or microtasks in one tick does not keep its memory (revolt/event-loop's
 * SplQueue frees its nodes), which its testNoMemoryLeak tests check. */
#define EVENTLOOP_QUEUE_KEPT_CAPACITY 64

/* {{{ Callbacks */
static eventloop_cb *eventloop_cb_create(eventloop_cb_type type, zend_string *id, zval *closure)
{
	eventloop_cb *cb = ecalloc(1, sizeof(eventloop_cb));

	cb->refcount = 1;
	cb->type = (uint8_t)type;
	cb->enabled = true;
	cb->referenced = true;
	cb->invokable = false;
	cb->id = id;
	ZVAL_COPY(&cb->closure, closure);
	ZVAL_UNDEF(&cb->stream);
	cb->fd = -1;
	cb->heap_index = UINT32_MAX;

	return cb;
}

void eventloop_cb_addref(eventloop_cb *cb)
{
	ZEND_ASSERT(cb->refcount > 0);
	cb->refcount++;
}

void eventloop_cb_release(eventloop_cb *cb)
{
	ZEND_ASSERT(cb->refcount > 0);

	if (--cb->refcount == 0) {
		zend_string_release(cb->id);
		zval_ptr_dtor(&cb->stream);
		zval_ptr_dtor(&cb->closure);
		efree(cb);
	}
}

static void eventloop_cb_table_dtor(zval *zv)
{
	eventloop_cb_release(Z_PTR_P(zv));
}

static void eventloop_cb_table_put(HashTable *ht, eventloop_cb *cb)
{
	if (zend_hash_add_ptr(ht, cb->id, cb)) {
		eventloop_cb_addref(cb);
	}
}

/* `$queue = []`, once per tick for each enable queue. A table that once grew
 * large is re-initialized (O(1), unlike zend_hash_clean(), which resets its
 * whole hash index); a small one is cleaned in place, keeping its buckets
 * for the next tick, and an untouched one needs nothing. */
static void eventloop_cb_table_reset(HashTable *ht)
{
	if (ht->nNumUsed == 0) {
		return;
	}

	if (ht->nTableSize <= 8) {
		zend_hash_clean(ht);
		return;
	}

	zend_hash_destroy(ht);
	zend_hash_init(ht, 8, NULL, eventloop_cb_table_dtor, 0);
}

static zend_always_inline eventloop_cb *eventloop_driver_find(eventloop_driver *d, zend_string *id)
{
	return zend_hash_find_ptr(&d->callbacks, id);
}

eventloop_cb *eventloop_driver_find_or_throw(eventloop_driver *d, zend_string *id)
{
	eventloop_cb *cb = eventloop_driver_find(d, id);

	if (UNEXPECTED(!cb)) {
		eventloop_throw_invalid_identifier(id);
	}

	return cb;
}
/* }}} */

/* {{{ Capacity growth (guarded against overflow) */
static bool eventloop_next_capacity(uint32_t current, size_t element_size, uint32_t *next, const char *name)
{
	if (current == 0) {
		*next = EVENTLOOP_QUEUE_INITIAL_CAPACITY;
	} else {
		if (UNEXPECTED(current > UINT32_MAX / 2)) {
			zend_throw_error(NULL, "Event loop %s capacity exceeded", name);
			return false;
		}
		*next = current * 2;
	}

	if (UNEXPECTED((size_t)*next > SIZE_MAX / element_size)) {
		zend_throw_error(NULL, "Event loop %s allocation size exceeded", name);
		return false;
	}

	return true;
}
/* }}} */

/* {{{ Callback queue (SplQueue<DriverCallback>) */
static bool eventloop_cbq_push(eventloop_driver *d, eventloop_cb *cb)
{
	if (d->cbq_count >= d->cbq_capacity) {
		uint32_t new_capacity, i;
		eventloop_cb **data;

		if (!eventloop_next_capacity(d->cbq_capacity, sizeof(eventloop_cb *), &new_capacity, "callback queue")) {
			return false;
		}

		data = safe_emalloc(new_capacity, sizeof(eventloop_cb *), 0);
		for (i = 0; i < d->cbq_count; i++) {
			data[i] = d->callback_queue[(d->cbq_head + i) % d->cbq_capacity];
		}
		if (d->callback_queue) {
			efree(d->callback_queue);
		}
		d->callback_queue = data;
		d->cbq_capacity = new_capacity;
		d->cbq_head = 0;
	}

	eventloop_cb_addref(cb);
	d->callback_queue[(d->cbq_head + d->cbq_count) % d->cbq_capacity] = cb;
	d->cbq_count++;
	return true;
}

/* Transfers the queue's reference to the caller. */
static eventloop_cb *eventloop_cbq_shift(eventloop_driver *d)
{
	eventloop_cb *cb;

	ZEND_ASSERT(d->cbq_count > 0);

	cb = d->callback_queue[d->cbq_head];
	d->cbq_head = (d->cbq_head + 1) % d->cbq_capacity;
	d->cbq_count--;

	if (d->cbq_count == 0 && UNEXPECTED(d->cbq_capacity > EVENTLOOP_QUEUE_KEPT_CAPACITY)) {
		efree(d->callback_queue);
		d->callback_queue = NULL;
		d->cbq_capacity = 0;
		d->cbq_head = 0;
	}

	return cb;
}
/* }}} */

/* {{{ Microtask queue (SplQueue<array{\Closure, array}>) */
/* The slot at the tail of the queue (not yet counted), or NULL with an exception. */
static eventloop_microtask *eventloop_mtq_reserve(eventloop_driver *d)
{
	uint32_t i;

	if (d->mtq_count >= d->mtq_capacity) {
		uint32_t new_capacity;
		eventloop_microtask *data;

		if (!eventloop_next_capacity(d->mtq_capacity, sizeof(eventloop_microtask), &new_capacity, "microtask queue")) {
			return NULL;
		}

		data = safe_emalloc(new_capacity, sizeof(eventloop_microtask), 0);
		for (i = 0; i < d->mtq_count; i++) {
			data[i] = d->microtasks[(d->mtq_head + i) % d->mtq_capacity];
		}
		if (d->microtasks) {
			efree(d->microtasks);
		}
		d->microtasks = data;
		d->mtq_capacity = new_capacity;
		d->mtq_head = 0;
	}

	return &d->microtasks[(d->mtq_head + d->mtq_count) % d->mtq_capacity];
}

static bool eventloop_mtq_push(eventloop_driver *d, zval *closure, uint32_t argc, zval *args)
{
	eventloop_microtask *mt = eventloop_mtq_reserve(d);
	uint32_t i;

	if (!mt) {
		return false;
	}

	ZEND_ASSERT(Z_TYPE_P(closure) == IS_OBJECT);
	mt->kind = EVENTLOOP_MT_CLOSURE;
	ZVAL_OBJ_COPY(&mt->closure, Z_OBJ_P(closure));

	/* The arguments, if any, as the packed list they are called with. */
	ZVAL_UNDEF(&mt->args);
	if (argc != 0) {
		HashTable *list = zend_new_array(argc);

		zend_hash_real_init_packed(list);
		ZEND_HASH_FILL_PACKED(list) {
			for (i = 0; i < argc; i++) {
				Z_TRY_ADDREF(args[i]);
				ZEND_HASH_FILL_ADD(&args[i]);
			}
		} ZEND_HASH_FILL_END();
		ZVAL_ARR(&mt->args, list);
	}

	d->mtq_count++;
	return true;
}

static void eventloop_mtq_shift(eventloop_driver *d, eventloop_microtask *out)
{
	ZEND_ASSERT(d->mtq_count > 0);

	*out = d->microtasks[d->mtq_head];
	d->mtq_head = (d->mtq_head + 1) % d->mtq_capacity;
	d->mtq_count--;

	if (d->mtq_count == 0 && UNEXPECTED(d->mtq_capacity > EVENTLOOP_QUEUE_KEPT_CAPACITY)) {
		efree(d->microtasks);
		d->microtasks = NULL;
		d->mtq_capacity = 0;
		d->mtq_head = 0;
	}
}
/* }}} */

/* {{{ Callback identifiers: "a", "b", ..., "z", "aa", ... (str_increment) */
static zend_string *eventloop_callback_id(eventloop_driver *d)
{
	zend_string *id = d->next_id;
	size_t len = ZSTR_LEN(id);
	zend_string *next = zend_string_alloc(len + 1, 0);
	char *p = ZSTR_VAL(next) + 1;
	size_t i = len;
	bool carry = true;

	memcpy(p, ZSTR_VAL(id), len);

	while (carry && i > 0) {
		i--;
		if (p[i] == 'z') {
			p[i] = 'a';
		} else {
			p[i]++;
			carry = false;
		}
	}

	if (carry) {
		ZSTR_VAL(next)[0] = 'a';
		ZSTR_VAL(next)[len + 1] = '\0';
	} else {
		memmove(ZSTR_VAL(next), p, len);
		ZSTR_VAL(next)[len] = '\0';
		ZSTR_LEN(next) = len;
	}

	d->next_id = next;
	return id;
}
/* }}} */

/* {{{ Fibers and closures */

/* {{{ Kinetis\EventLoop\Internal\CallbackFiber
 *
 * The callback fiber runs CallbackFiber::run() bound to a context object.
 * While a callback or microtask is invoked, the context owns the closure
 * and its arguments: as the context is reachable from the fiber's frames,
 * the cycle collector sees them the way it sees the local variables of
 * revolt/event-loop's callback fiber closure.
 *
 * PHP 8.6's zend_call_function() holds a reference to the $this of the
 * function it calls until the call returns (pinned_this in Zend/
 * zend_execute_API.c), which no GC handler reports: while the fiber is
 * suspended inside a call, the cycle collector would count the reference as
 * external and never collect the cycle. Both such references are reported:
 * the one on the context, held by the call to CallbackFiber::run() that
 * runs the fiber, by run()'s own frame (see CallbackFiber::run()), and the
 * one on the $this of the callback or microtask being invoked by the
 * context (pinned). */
typedef struct _eventloop_fiber_context {
	zval driver;
	eventloop_cb *cb;      /* Callback being invoked */
	zval closure;       /* Microtask being invoked (the Fiber of a resume) */
	zval value;         /* Value of a resume being invoked, or UNDEF */
	zval *params;       /* Microtask arguments still owned by the context */
	uint32_t argc;
#if PHP_VERSION_ID >= 80600
	zend_object *pinned; /* $this pinned by the call in progress (not owned) */
#endif
	uint8_t kind;       /* eventloop_context_kind: what driver is and which method may run */
	bool running;       /* run() or runErrorHandler() is running on the context */
	/* Callback fiber: the references to the context and to the closure the
	 * fiber runs, and the fiber's stack size, when run() began, before any
	 * PHP code could take one (see eventloop_callback_fiber_park()). */
	uint32_t context_refs;
	uint32_t closure_refs;
	size_t stack_size;
	zend_object std;
} eventloop_fiber_context;

static zend_object_handlers eventloop_fiber_context_handlers;

static zend_always_inline eventloop_fiber_context *eventloop_fiber_context_from_obj(zend_object *obj)
{
	return (eventloop_fiber_context *)((char *)obj - offsetof(eventloop_fiber_context, std));
}

static void eventloop_fiber_context_clear_params(eventloop_fiber_context *ctx)
{
	uint32_t i;

	if (ctx->params) {
		zval *params = ctx->params;
		uint32_t argc = ctx->argc;

		ctx->params = NULL;
		ctx->argc = 0;
		for (i = 0; i < argc; i++) {
			zval_ptr_dtor(&params[i]);
		}
		efree(params);
	}
}

static zend_object *eventloop_fiber_context_create_object(zend_class_entry *ce)
{
	eventloop_fiber_context *ctx = zend_object_alloc(sizeof(eventloop_fiber_context), ce);

	zend_object_std_init(&ctx->std, ce);
	object_properties_init(&ctx->std, ce);
	ctx->std.handlers = &eventloop_fiber_context_handlers;

	ZVAL_UNDEF(&ctx->driver);
	ZVAL_UNDEF(&ctx->closure);
	ZVAL_UNDEF(&ctx->value);
	ctx->cb = NULL;
	ctx->params = NULL;
	ctx->argc = 0;
#if PHP_VERSION_ID >= 80600
	ctx->pinned = NULL;
#endif
	ctx->kind = EVENTLOOP_CONTEXT_NONE;
	ctx->running = false;
	ctx->context_refs = 0;
	ctx->closure_refs = 0;
	ctx->stack_size = 0;

	return &ctx->std;
}

static void eventloop_fiber_context_free_object(zend_object *obj)
{
	eventloop_fiber_context *ctx = eventloop_fiber_context_from_obj(obj);

	if (ctx->cb) {
		eventloop_cb_release(ctx->cb);
		ctx->cb = NULL;
	}
	eventloop_fiber_context_clear_params(ctx);
	zval_ptr_dtor(&ctx->closure);
	zval_ptr_dtor(&ctx->value);
	zval_ptr_dtor(&ctx->driver);

	zend_object_std_dtor(obj);
}

static HashTable *eventloop_fiber_context_get_gc(zend_object *obj, zval **table, int *n)
{
	eventloop_fiber_context *ctx = eventloop_fiber_context_from_obj(obj);
	zend_get_gc_buffer *buf = zend_get_gc_buffer_create();
	uint32_t i;

	zend_get_gc_buffer_add_zval(buf, &ctx->driver);
	zend_get_gc_buffer_add_zval(buf, &ctx->closure);
	zend_get_gc_buffer_add_zval(buf, &ctx->value);
	for (i = 0; i < ctx->argc; i++) {
		zend_get_gc_buffer_add_zval(buf, &ctx->params[i]);
	}
	/* A callback still referenced by the driver is reported by the driver. */
	if (ctx->cb && ctx->cb->refcount == 1) {
		zend_get_gc_buffer_add_zval(buf, &ctx->cb->closure);
	}
#if PHP_VERSION_ID >= 80600
	/* The reference zend_call_function() holds while the call is in progress. */
	if (ctx->pinned) {
		zend_get_gc_buffer_add_obj(buf, ctx->pinned);
	}
#endif
	zend_get_gc_buffer_use(buf, table, n);

	return zend_std_get_properties(obj);
}

static zend_function *eventloop_fiber_context_get_constructor(zend_object *obj)
{
	zend_throw_error(NULL, "Cannot directly construct %s", ZSTR_VAL(obj->ce->name));
	return NULL;
}
/* }}} */

/* The method of Internal\CallbackFiber that runs on a context of that kind. */
static const char *eventloop_context_method(eventloop_context_kind kind)
{
	switch (kind) {
		case EVENTLOOP_CONTEXT_CALLBACK_FIBER: return "run";
		case EVENTLOOP_CONTEXT_ERROR_HANDLER: return "runErrorHandler";
		case EVENTLOOP_CONTEXT_TRACING_WRAPPER: return "invokeWrapped";
		case EVENTLOOP_CONTEXT_STREAM_SELECT_ERROR: return "handleStreamSelectError";
		default: return NULL;
	}
}

/* A fake closure of the Internal\CallbackFiber method for that kind, bound to
 * a new context owning owner (as driver), closure and value (the latter two
 * optional): the context reports them to the cycle collector. */
void eventloop_context_closure(zval *out, eventloop_context_kind kind, zend_object *owner, zval *closure, zval *value)
{
	zval context;
	eventloop_fiber_context *ctx;
	const char *method = eventloop_context_method(kind);
	char lower[32];
	size_t i, len;

	ZEND_ASSERT(method && owner);
	len = strlen(method);
	ZEND_ASSERT(len < sizeof(lower));
	for (i = 0; i <= len; i++) {
		lower[i] = zend_tolower_ascii(method[i]);
	}

	object_init_ex(&context, eventloop_callback_fiber_ce);
	ctx = eventloop_fiber_context_from_obj(Z_OBJ(context));
	ctx->kind = (uint8_t)kind;
	if (owner) {
		ZVAL_OBJ_COPY(&ctx->driver, owner);
	}
	if (closure) {
		ZVAL_COPY(&ctx->closure, closure);
	}
	if (value) {
		ZVAL_COPY(&ctx->value, value);
	}
	eventloop_method_closure(out, eventloop_callback_fiber_ce, lower, Z_OBJ(context));
	zval_ptr_dtor(&context);
}

/* Contexts are reachable from userland (debug_backtrace() with
 * DEBUG_BACKTRACE_PROVIDE_OBJECT gives the $this of their frames) and their
 * private methods through reflection: a method only runs on a context made
 * for it, whose owner then has the type the method casts it to. */
zend_object *eventloop_context_owner(zend_object *context, eventloop_context_kind kind, const char *method)
{
	eventloop_fiber_context *ctx;

	if (context->ce == eventloop_callback_fiber_ce) {
		ctx = eventloop_fiber_context_from_obj(context);
		if (ctx->kind == kind && Z_TYPE(ctx->driver) == IS_OBJECT) {
			return Z_OBJ(ctx->driver);
		}
	}

	zend_throw_error(NULL, "Kinetis\\EventLoop\\Internal\\CallbackFiber::%s() cannot be called on this context", method);
	return NULL;
}

/* run() and runErrorHandler() run only as the body of the fiber their context
 * was made for, once: called otherwise, they would run the loop or the error
 * handler in another fiber, or over the context's call in progress. */
static bool eventloop_context_enter_fiber_body(eventloop_fiber_context *ctx, const char *method)
{
	zend_fiber *fiber = EG(active_fiber);
	zend_object *bound = NULL;

	if (fiber && Z_TYPE(fiber->fci.function_name) == IS_OBJECT
		&& Z_OBJCE(fiber->fci.function_name) == zend_ce_closure) {
#if PHP_VERSION_ID >= 80600
		/* PHP 8.6 returns the bound object instead of a zval. */
		bound = zend_get_closure_this_ptr(&fiber->fci.function_name);
#else
		zval *this_ptr = zend_get_closure_this_ptr(&fiber->fci.function_name);

		bound = this_ptr && Z_TYPE_P(this_ptr) == IS_OBJECT ? Z_OBJ_P(this_ptr) : NULL;
#endif
	}

	if (ctx->running || bound != &ctx->std) {
		zend_throw_error(NULL, "Kinetis\\EventLoop\\Internal\\CallbackFiber::%s() can only run as the body of its own fiber", method);
		return false;
	}

	ctx->running = true;
	return true;
}

/* The context a callback fiber's closure is bound to. */
static eventloop_fiber_context *eventloop_callback_fiber_context(zend_object *fiber)
{
	zval *function = &((zend_fiber *)fiber)->fci.function_name;
	zend_object *bound;

#if PHP_VERSION_ID >= 80600
	bound = zend_get_closure_this_ptr(function);
#else
	bound = Z_OBJ_P(zend_get_closure_this_ptr(function));
#endif
	return eventloop_fiber_context_from_obj(bound);
}

/* Revolt 1.1.0 ends a callback fiber lost to a callback (the callback
 * suspended it) once the callback returns, and creates a new Fiber whenever
 * the callback fiber is lost: amphp's async() does so for every request that
 * awaits. A Fiber is a stack mapped and unmapped by the engine (mmap(),
 * mprotect(), madvise(), prctl(), munmap(), and the page faults of a new
 * stack), which nothing lets an extension reuse.
 *
 * A lost callback fiber whose callback returned has only its own run() frame
 * left. If the callback fiber resumed it with a DriverSuspension::resume()
 * microtask, PHP code holds no reference to it (only that microtask does),
 * none to its context or its closure beyond those they
 * had when run() began, and no weak one to any of them (WeakMap,
 * WeakReference, FiberLocal, the driver's suspensions), nothing can tell it
 * from a terminated fiber: instead of ending, it waits with the internal
 * marker, as an idle callback fiber does, and becomes the next callback
 * fiber, where a new Fiber would start in the same state. Otherwise, or with
 * a fiber.stack_size it was not created with, it ends as Revolt's does.
 * Returns true once the fiber is the callback fiber, false if it must end. */
#define EVENTLOOP_SPARE_FIBERS_MAX 64

static void eventloop_suspend_internal(eventloop_driver *d);

static bool eventloop_callback_fiber_park(eventloop_driver *d, eventloop_fiber_context *ctx, zend_object *fiber)
{
	zend_object *closure = Z_OBJ(((zend_fiber *)fiber)->fci.function_name);
	zend_fiber *resumer;
	eventloop_fiber_context *resumer_ctx;

	if (Z_TYPE(d->callback_fiber) != IS_OBJECT) {
		return false;
	}
	resumer = (zend_fiber *)Z_OBJ(d->callback_fiber);
	resumer_ctx = eventloop_callback_fiber_context(&resumer->std);
	if (((zend_fiber *)fiber)->caller != &resumer->context
		|| Z_TYPE(resumer_ctx->closure) != IS_OBJECT || Z_OBJ(resumer_ctx->closure) != fiber
		|| GC_REFCOUNT(fiber) != 1
		|| GC_REFCOUNT(&ctx->std) != ctx->context_refs
		|| GC_REFCOUNT(closure) != ctx->closure_refs
		|| ((GC_FLAGS(fiber) | GC_FLAGS(&ctx->std) | GC_FLAGS(closure)) & IS_OBJ_WEAKLY_REFERENCED)
		|| ctx->stack_size != EG(fiber_stack_size)
		|| d->spare_count >= EVENTLOOP_SPARE_FIBERS_MAX) {
		return false;
	}

	if (d->spare_count == d->spare_capacity) {
		d->spare_capacity = d->spare_capacity ? d->spare_capacity * 2 : 8;
		d->spare_fibers = safe_erealloc(d->spare_fibers, d->spare_capacity, sizeof(zval), 0);
	}
	ZVAL_OBJ_COPY(&d->spare_fibers[d->spare_count++], fiber);

	eventloop_suspend_internal(d);

	/* Resumed as the callback fiber, or destroyed (an unwind exit). */
	return !EG(exception) && fiber == Z_OBJ(d->callback_fiber);
}

static void eventloop_create_callback_fiber(eventloop_driver *d)
{
	zval closure, fiber;

	while (d->spare_count > 0) {
		zval old, spare;

		ZVAL_COPY_VALUE(&spare, &d->spare_fibers[--d->spare_count]);
		if (eventloop_callback_fiber_context(Z_OBJ(spare))->stack_size != EG(fiber_stack_size)) {
			zval_ptr_dtor(&spare);
			if (EG(exception)) {
				return;
			}
			continue;
		}

		ZVAL_COPY_VALUE(&old, &d->callback_fiber);
		ZVAL_COPY_VALUE(&d->callback_fiber, &spare);
		zval_ptr_dtor(&old);
		return;
	}

	eventloop_context_closure(&closure, EVENTLOOP_CONTEXT_CALLBACK_FIBER, &d->std, NULL, NULL);

	if (eventloop_fiber_create(&fiber, &closure)) {
		zval old;
		ZVAL_COPY_VALUE(&old, &d->callback_fiber);
		ZVAL_COPY_VALUE(&d->callback_fiber, &fiber);
		zval_ptr_dtor(&old);
	}
	zval_ptr_dtor(&closure);
}

/* $this->interrupt: {main} resumes with payload, or throws it. A previous
 * interrupt is overridden (an uncaught exception must not be hidden). */
static void eventloop_set_interrupt(eventloop_driver *d, bool is_throw, zval *payload)
{
	zval old;

	ZVAL_COPY_VALUE(&old, &d->interrupt);
	ZVAL_COPY(&d->interrupt, payload);
	d->interrupt_throw = is_throw;
	zval_ptr_dtor(&old);
}

/* DriverSuspension: resume {main} with a value or an exception. */
void eventloop_driver_set_interrupt(eventloop_driver *d, bool is_throw, zval *payload)
{
	eventloop_set_interrupt(d, is_throw, payload);
}

static zend_always_inline bool eventloop_has_interrupt(eventloop_driver *d)
{
	return Z_TYPE(d->interrupt) != IS_UNDEF;
}

static void eventloop_suspend_internal(eventloop_driver *d)
{
	zval retval;

	eventloop_fiber_suspend(&d->marker, &retval);
	zval_ptr_dtor(&retval);
}
/* }}} */

/* {{{ Errors: AbstractDriver::error() */
static void eventloop_driver_error(eventloop_driver *d, zval *closure, zend_object *exception)
{
	if (Z_TYPE(d->error_handler) == IS_NULL) {
		/* Explicitly override the previous interrupt if it exists in this
		 * case, hiding the exception is worse. */
		zval payload;

		if (instanceof_function(exception->ce, eventloop_uncaught_throwable_ce)) {
			ZVAL_OBJ_COPY(&payload, exception);
		} else {
			eventloop_uncaught_throwable_create(&payload, false, closure, exception);
			if (UNEXPECTED(EG(exception))) {
				zval_ptr_dtor(&payload);
				return;
			}
		}

		eventloop_set_interrupt(d, true, &payload);
		zval_ptr_dtor(&payload);
		return;
	}

	{
		zval fiber, closure, value, retval;
		bool created;

		ZVAL_OBJ(&value, exception);
		eventloop_context_closure(&closure, EVENTLOOP_CONTEXT_ERROR_HANDLER, &d->std, &d->error_handler, &value);
		created = eventloop_fiber_create(&fiber, &closure);
		zval_ptr_dtor(&closure);
		if (!created) {
			return;
		}

		eventloop_fiber_start(Z_OBJ(fiber), 0, NULL, &retval);
		zval_ptr_dtor(&retval);
		zval_ptr_dtor(&fiber);
	}
}

/* Handles the exception thrown by user code, if any.
 * Returns false if the exception must propagate (exit or fiber destruction). */
static bool eventloop_handle_exception(eventloop_driver *d, zval *closure)
{
	zend_object *exception;

	if (EXPECTED(!EG(exception))) {
		return true;
	}

	if (eventloop_exception_is_unwind()) {
		return false;
	}

	exception = eventloop_take_exception();
	eventloop_driver_error(d, closure, exception);
	OBJ_RELEASE(exception);

	return !eventloop_exception_is_unwind();
}
/* }}} */

/* {{{ AbstractDriver::enqueueCallback() */
void eventloop_driver_enqueue_callback(eventloop_driver *d, eventloop_cb *cb)
{
	if (eventloop_cbq_push(d, cb)) {
		d->idle = false;
	}
}
/* }}} */

/* {{{ Seconds until the next timer expires; returns false if there are no timers. */
bool eventloop_driver_get_timeout(eventloop_driver *d, double *timeout)
{
	double expiration;

	if (!eventloop_timer_queue_peek(&d->timers, &expiration)) {
		return false;
	}

	expiration -= eventloop_now();
	*timeout = expiration > 0 ? expiration : 0.0;
	return true;
}
/* }}} */

/* {{{ AbstractDriver::isEmpty() */
static bool eventloop_is_empty(eventloop_driver *d)
{
	eventloop_cb *cb;

	ZEND_HASH_FOREACH_PTR(&d->callbacks, cb) {
		if (cb->enabled && cb->referenced) {
			return false;
		}
	} ZEND_HASH_FOREACH_END();

	return true;
}
/* }}} */

/* {{{ AbstractDriver::invokeMicrotasks() */
/* Brackets a call to closure the context makes (see eventloop_fiber_context). */
#if PHP_VERSION_ID >= 80600
# define EVENTLOOP_CTX_PIN_BEGIN(ctx, closure) do { \
		zend_object *eventloop_prev_pinned = (ctx)->pinned; \
		(ctx)->pinned = eventloop_closure_pinned_this(closure)
# define EVENTLOOP_CTX_PIN_END(ctx) \
		(ctx)->pinned = eventloop_prev_pinned; \
	} while (0)
#else
# define EVENTLOOP_CTX_PIN_BEGIN(ctx, closure) do {
# define EVENTLOOP_CTX_PIN_END(ctx) } while (0)
#endif

static void eventloop_invoke_microtasks(eventloop_driver *d, zend_object *fiber, eventloop_fiber_context *ctx)
{
	while (d->mtq_count > 0) {
		eventloop_microtask mt;
		zval retval;
		bool propagate;

		eventloop_mtq_shift(d, &mt);

		/* The context owns the microtask while it runs. */
		ZVAL_COPY_VALUE(&ctx->closure, &mt.closure);

		if (mt.kind == EVENTLOOP_MT_RESUME) {
			ZVAL_COPY_VALUE(&ctx->value, &mt.args);

			/* DriverSuspension::resumeFiber(): the fiber may have been
			 * destroyed with its suspension by the cycle collector. */
			if (!eventloop_fiber_is_terminated(&ctx->closure)) {
				eventloop_fiber_resume(Z_OBJ(ctx->closure), &ctx->value, &retval);
				zval_ptr_dtor(&retval);
			}

			/* Released in the order the closure's arguments were, after
			 * clearing the context: a destructor they run may re-enter the
			 * loop and must not see them. */
			{
				zval fiber_zv, value;

				ZVAL_COPY_VALUE(&fiber_zv, &ctx->closure);
				ZVAL_UNDEF(&ctx->closure);
				ZVAL_COPY_VALUE(&value, &ctx->value);
				ZVAL_UNDEF(&ctx->value);
				zval_ptr_dtor(&fiber_zv);
				zval_ptr_dtor(&value);
			}

			if (EG(exception)) {
				/* Described as the resumeFiber closure Revolt's would be
				 * (UncaughtThrowable messages), built only when needed. */
				zval desc;

				eventloop_method_closure(&desc, eventloop_driver_suspension_ce, "resumefiber", NULL);
				propagate = !eventloop_handle_exception(d, &desc);
				zval_ptr_dtor(&desc);
			} else {
				propagate = false;
			}
		} else {
			if (Z_TYPE(mt.args) == IS_ARRAY) {
				zval *arg;
				uint32_t i = 0;
				uint32_t argc = zend_hash_num_elements(Z_ARRVAL(mt.args));

				ctx->params = safe_emalloc(argc, sizeof(zval), 0);
				ZEND_HASH_FOREACH_VAL(Z_ARRVAL(mt.args), arg) {
					ZVAL_COPY(&ctx->params[i++], arg);
				} ZEND_HASH_FOREACH_END();
				ctx->argc = argc;

				/* Clear $args to allow garbage collection. */
				zval_ptr_dtor(&mt.args);
			}

			ZVAL_UNDEF(&retval);
			EVENTLOOP_CTX_PIN_BEGIN(ctx, &ctx->closure);
			if (ctx->params && eventloop_closure_can_consume_args(&ctx->closure, ctx->argc, ctx->params)) {
				/* $callback(...$args, ...($args = [])): the call frame takes the
				 * arguments over, so the context no longer owns nor reports them. */
				zval *params = ctx->params;
				uint32_t argc = ctx->argc;

				ctx->params = NULL;
				ctx->argc = 0;
				eventloop_call_closure_consuming(&ctx->closure, &retval, argc, params);
				efree(params);
			} else if (ctx->params) {
				eventloop_call_closure(&ctx->closure, &retval, ctx->argc, ctx->params);
			} else {
				eventloop_call_closure(&ctx->closure, &retval, 0, NULL);
			}
			EVENTLOOP_CTX_PIN_END(ctx);
			zval_ptr_dtor(&retval);

			eventloop_fiber_context_clear_params(ctx);

			propagate = !eventloop_handle_exception(d, &ctx->closure);
		}
		if (propagate) {
			zval_ptr_dtor(&ctx->closure);
			ZVAL_UNDEF(&ctx->closure);
			return;
		}

		eventloop_fiber_local_clear();

		{
			zval closure;
			ZVAL_COPY_VALUE(&closure, &ctx->closure);
			ZVAL_UNDEF(&ctx->closure);
			zval_ptr_dtor(&closure);
		}

		if (fiber != Z_OBJ(d->callback_fiber)) {
			return;
		}

		if (eventloop_has_interrupt(d)) {
			eventloop_suspend_internal(d);
			if (EG(exception)) {
				return;
			}
		}
	}
}
/* }}} */

/* {{{ AbstractDriver::invokeCallbacks(): runs the callback fiber while
 * microtasks or callbacks are queued. Where Revolt's loop fiber suspends
 * with an interrupt, this returns EVENTLOOP_STEP_INTERRUPT: entered again, it
 * goes on with the queues as the resumed loop fiber would. */
static eventloop_loop_step eventloop_invoke_callbacks(eventloop_driver *d)
{
	while (d->mtq_count > 0 || d->cbq_count > 0) {
		zval yielded;

		ZVAL_UNDEF(&yielded);

		/* The replacement may be a spare, suspended (see eventloop_callback_fiber_park()). */
		if (eventloop_fiber_is_terminated(&d->callback_fiber)) {
			eventloop_create_callback_fiber(d);
		}

		if (eventloop_fiber_is_suspended(&d->callback_fiber)) {
			eventloop_fiber_resume(Z_OBJ(d->callback_fiber), NULL, &yielded);
		} else {
			eventloop_fiber_start(Z_OBJ(d->callback_fiber), 0, NULL, &yielded);
		}

		if (EG(exception)) {
			zval_ptr_dtor(&yielded);
			return EVENTLOOP_STEP_EXCEPTION;
		}

		if (Z_TYPE(yielded) != IS_OBJECT || Z_OBJ(yielded) != Z_OBJ(d->marker)) {
			eventloop_create_callback_fiber(d);
		}

		zval_ptr_dtor(&yielded);

		if (eventloop_has_interrupt(d)) {
			return EVENTLOOP_STEP_INTERRUPT;
		}
	}

	return EVENTLOOP_STEP_DONE;
}
/* }}} */

/* {{{ AbstractDriver::tick() up to its invokeCallbacks(): activates the
 * enabled callbacks and computes $blocking (d->tick_blocking). Returns false
 * with an exception. */
static bool eventloop_tick_start(eventloop_driver *d, bool previous_idle)
{
	eventloop_cb *cb;

	ZEND_HASH_FOREACH_PTR(&d->enable_queue, cb) {
		d->backend->activate(d, cb);
		if (UNEXPECTED(EG(exception))) {
			return false;
		}
	} ZEND_HASH_FOREACH_END();

	ZEND_HASH_FOREACH_PTR(&d->enable_queue, cb) {
		cb->invokable = true;
	} ZEND_HASH_FOREACH_END();

	eventloop_cb_table_reset(&d->enable_queue);

	ZEND_HASH_FOREACH_PTR(&d->enable_defer_queue, cb) {
		cb->invokable = true;
		eventloop_driver_enqueue_callback(d, cb);
	} ZEND_HASH_FOREACH_END();

	eventloop_cb_table_reset(&d->enable_defer_queue);

	if (UNEXPECTED(EG(exception))) {
		return false;
	}

	d->tick_blocking = previous_idle && !d->stopped && !eventloop_is_empty(d);
	return true;
}
/* }}} */

/* {{{ The loop, run in place
 *
 * Revolt runs the loop in a dedicated fiber: run() and {main}'s
 * Suspension::suspend() resume it, and it suspends back to {main} with an
 * interrupt when {main} must be resumed or must throw. An await of {main}
 * thus switches main -> loop fiber -> callback fiber -> loop fiber -> main.
 *
 * Here the loop runs on the stack of whoever waits for it, which is always
 * {main} (run() and {main}'s suspend() are its only entries; a fiber's
 * suspend() just suspends back to its resumer). The loop fiber's body
 * (AbstractDriver::loopFiber() with tick() and invokeCallbacks()) is a
 * resumable state machine: d->phase records the point where the loop fiber
 * would be suspended, so returning EVENTLOOP_STEP_INTERRUPT to {main} and
 * entering again later goes on exactly where the loop fiber would have been
 * resumed. The interrupt is d->interrupt (a value and a flag) instead of an
 * array. Callbacks and microtasks still run in the callback fiber, which
 * suspends to the loop with the marker as before: an await of {main} now
 * switches main -> callback fiber -> main.
 *
 * Observable differences, beyond stack traces: code the loop itself runs on
 * {main}'s stack outside of the callback fiber (destructors run by the
 * loop's own releases) sees no current fiber, and suspending {main} there
 * throws "The event loop is already running". */
static eventloop_loop_step eventloop_loop_continue(eventloop_driver *d)
{
	eventloop_loop_step step;

	for (;;) {
		switch ((eventloop_loop_phase)d->phase) {
			case EVENTLOOP_PHASE_IDLE:
				/* The loop fiber starts. */
				d->stopped = false;
				d->phase = EVENTLOOP_PHASE_FIRST;
				ZEND_FALLTHROUGH;

			case EVENTLOOP_PHASE_FIRST:
			case EVENTLOOP_PHASE_AFTER_TICK:
				/* Invoke microtasks if we have some / invokeCallbacks() after tick() */
				step = eventloop_invoke_callbacks(d);
				if (step != EVENTLOOP_STEP_DONE) {
					goto leave;
				}
				d->phase = EVENTLOOP_PHASE_TOP;
				break;

			case EVENTLOOP_PHASE_TOP:
				if (d->stopped) {
					d->phase = EVENTLOOP_PHASE_IDLE;
					return EVENTLOOP_STEP_DONE;
				}

				if (eventloop_has_interrupt(d)) {
					d->phase = EVENTLOOP_PHASE_TOP_RESUMED;
					return EVENTLOOP_STEP_INTERRUPT;
				}
				ZEND_FALLTHROUGH;

			case EVENTLOOP_PHASE_TOP_RESUMED: {
				bool previous_idle;

				if (eventloop_is_empty(d)) {
					d->phase = EVENTLOOP_PHASE_IDLE;
					return EVENTLOOP_STEP_DONE;
				}

				previous_idle = d->idle;
				d->idle = true;

				if (!eventloop_tick_start(d, previous_idle)) {
					step = EVENTLOOP_STEP_EXCEPTION;
					goto leave;
				}

				if (d->tick_blocking) {
					d->phase = EVENTLOOP_PHASE_TICK_INVOKE;
					break;
				}

				d->phase = EVENTLOOP_PHASE_AFTER_TICK;
				d->backend->dispatch(d, false);
				if (EG(exception)) {
					step = EVENTLOOP_STEP_EXCEPTION;
					goto leave;
				}
				break;
			}

			case EVENTLOOP_PHASE_TICK_INVOKE: {
				bool blocking;

				step = eventloop_invoke_callbacks(d);
				if (step != EVENTLOOP_STEP_DONE) {
					goto leave;
				}

				blocking = d->tick_blocking
					&& zend_hash_num_elements(&d->enable_defer_queue) == 0
					&& zend_hash_num_elements(&d->enable_queue) == 0;
				d->tick_blocking = false;

				d->phase = EVENTLOOP_PHASE_AFTER_TICK;
				d->backend->dispatch(d, blocking);
				if (EG(exception)) {
					step = EVENTLOOP_STEP_EXCEPTION;
					goto leave;
				}
				break;
			}
		}
	}

leave:
	if (step == EVENTLOOP_STEP_EXCEPTION) {
		/* The exception ends the loop (Revolt: the loop fiber terminates). */
		d->phase = EVENTLOOP_PHASE_IDLE;
		d->tick_blocking = false;
	}
	return step;
}

/* Runs the loop on the current stack. A bailout (fatal error) leaves it as
 * it leaves Revolt's loop fiber: terminated. */
static eventloop_loop_step eventloop_loop_run_in_place(eventloop_driver *d)
{
	eventloop_loop_step step = EVENTLOOP_STEP_DONE;

	d->in_loop = true;
	zend_try {
		step = eventloop_loop_continue(d);
	} zend_catch {
		d->in_loop = false;
		d->phase = EVENTLOOP_PHASE_IDLE;
		d->tick_blocking = false;
		zend_bailout();
	} zend_end_try();
	d->in_loop = false;

	if (UNEXPECTED(EG(exception)) && step != EVENTLOOP_STEP_EXCEPTION) {
		d->phase = EVENTLOOP_PHASE_IDLE;
		d->tick_blocking = false;
		step = EVENTLOOP_STEP_EXCEPTION;
	}

	return step;
}
/* }}} */

/* {{{ Callback fiber body */
static bool eventloop_invoke_callback(eventloop_driver *d, eventloop_fiber_context *ctx, eventloop_cb *cb)
{
	zval args[2], retval;
	uint32_t argc = 1;
	bool ok = true;

	ZVAL_STR_COPY(&args[0], cb->id);
	ZVAL_UNDEF(&args[1]);

	if (EVENTLOOP_CB_IS_STREAM(cb)) {
		ZVAL_COPY(&args[1], &cb->stream);
		argc = 2;
	} else if (cb->type == EVENTLOOP_CB_SIGNAL) {
		ZVAL_LONG(&args[1], cb->signal);
		argc = 2;
	}

	ZVAL_UNDEF(&retval);
	/* Only as wide as the call: what follows may run user code (the error
	 * handler) that drops the callback and its $this. */
	EVENTLOOP_CTX_PIN_BEGIN(ctx, &cb->closure);
	eventloop_call_closure(&cb->closure, &retval, argc, args);
	EVENTLOOP_CTX_PIN_END(ctx);

	zval_ptr_dtor(&args[0]);
	zval_ptr_dtor(&args[1]);

	if (!EG(exception) && Z_TYPE(retval) != IS_UNDEF && Z_TYPE(retval) != IS_NULL) {
		zval error;

		eventloop_invalid_callback_error_non_null_return(&error, cb->id, &cb->closure);
		if (!EG(exception)) {
			zend_throw_exception_object(&error);
		}
	}

	zval_ptr_dtor(&retval);

	if (EG(exception)) {
		ok = eventloop_handle_exception(d, &cb->closure);
	}

	return ok;
}

static zend_always_inline void eventloop_callback_fiber_run(eventloop_fiber_context *ctx)
{
	eventloop_driver *d;
	zend_object *fiber = eventloop_current_fiber();

	if (Z_TYPE(ctx->driver) != IS_OBJECT) {
		return;
	}

	d = eventloop_driver_from_obj(Z_OBJ(ctx->driver));

	/* Before any PHP code runs on the fiber (see eventloop_callback_fiber_park()). */
	ctx->context_refs = GC_REFCOUNT(&ctx->std);
	ctx->closure_refs = GC_REFCOUNT(Z_OBJ(((zend_fiber *)fiber)->fci.function_name));
	ctx->stack_size = EG(fiber_stack_size);

	do {
		eventloop_invoke_microtasks(d, fiber, ctx);
		if (EG(exception)) {
			return;
		}

		while (fiber == Z_OBJ(d->callback_fiber) && d->cbq_count > 0) {
			eventloop_cb *cb = eventloop_cbq_shift(d);
			bool ok;

			if (!zend_hash_exists(&d->callbacks, cb->id) || !cb->invokable) {
				eventloop_cb_release(cb);
				if (EG(exception)) {
					return;
				}
				continue;
			}

			/* The context owns the callback while it runs. */
			ctx->cb = cb;

			if (cb->type == EVENTLOOP_CB_DEFER) {
				eventloop_driver_cancel(d, cb->id);
			} else if (EVENTLOOP_CB_IS_TIMER(cb)) {
				if (cb->type == EVENTLOOP_CB_DELAY) {
					eventloop_driver_cancel(d, cb->id);
				} else {
					/* Disable and re-enable, so it's not executed repeatedly in the same tick
					 * See https://github.com/amphp/amp/issues/131 */
					eventloop_driver_disable(d, cb->id);
					eventloop_driver_enable(d, cb->id);
				}
			}

			ok = eventloop_invoke_callback(d, ctx, cb);

			if (ok) {
				eventloop_fiber_local_clear();
			}

			ctx->cb = NULL;
			eventloop_cb_release(cb);

			if (!ok) {
				return;
			}

			if (fiber != Z_OBJ(d->callback_fiber)) {
				break; /* Lost to the callback: ends or waits below. */
			}

			if (eventloop_has_interrupt(d)) {
				eventloop_suspend_internal(d);
				if (EG(exception)) {
					return;
				}
			}

			eventloop_invoke_microtasks(d, fiber, ctx);
			if (EG(exception)) {
				return;
			}
		}

		if (fiber != Z_OBJ(d->callback_fiber)) {
			if (!eventloop_callback_fiber_park(d, ctx, fiber)) {
				return;
			}
			continue;
		}

		eventloop_suspend_internal(d);
		if (EG(exception)) {
			return;
		}
	} while (true);
}

/* For the body of a fiber bound to a context (run(), runErrorHandler()).
 * On PHP 8.6, the zend_call_function() starting the fiber holds a reference
 * to the context until the method returns that no GC handler reports (see
 * eventloop_fiber_context). While the method runs, its frame reports $this like
 * a frame that owns it (ZEND_CALL_RELEASE_THIS, see
 * zend_unfinished_execution_gc_ex()), which the suspended fiber's GC handler
 * then reports; the flag is removed before returning, so that
 * zend_call_function() releases the reference only once. */
#if PHP_VERSION_ID >= 80600
# define EVENTLOOP_REPORT_PINNED_THIS_BEGIN() do { \
		bool eventloop_report_this = ZEND_CALL_KIND(execute_data) == ZEND_CALL_TOP_FUNCTION \
			&& (ZEND_CALL_INFO(execute_data) & (ZEND_CALL_HAS_THIS | ZEND_CALL_RELEASE_THIS)) == ZEND_CALL_HAS_THIS; \
		if (eventloop_report_this) { \
			ZEND_ADD_CALL_FLAG(execute_data, ZEND_CALL_RELEASE_THIS); \
		}
# define EVENTLOOP_REPORT_PINNED_THIS_END() \
		if (eventloop_report_this) { \
			ZEND_DEL_CALL_FLAG(execute_data, ZEND_CALL_RELEASE_THIS); \
		} \
	} while (0)
#else
# define EVENTLOOP_REPORT_PINNED_THIS_BEGIN() do {
# define EVENTLOOP_REPORT_PINNED_THIS_END() } while (0)
#endif

ZEND_METHOD(Kinetis_EventLoop_Internal_CallbackFiber, run)
{
	eventloop_fiber_context *ctx = eventloop_fiber_context_from_obj(Z_OBJ_P(ZEND_THIS));

	EVENTLOOP_PARSE_PARAMETERS_NONE();

	if (!eventloop_context_owner(Z_OBJ_P(ZEND_THIS), EVENTLOOP_CONTEXT_CALLBACK_FIBER, "run")
		|| !eventloop_context_enter_fiber_body(ctx, "run")) {
		RETURN_THROWS();
	}

	EVENTLOOP_REPORT_PINNED_THIS_BEGIN();
	eventloop_callback_fiber_run(ctx);
	EVENTLOOP_REPORT_PINNED_THIS_END();
	ctx->running = false;
}
/* }}} */

/* {{{ Error handler fiber body: CallbackFiber::runErrorHandler(), bound to a
 * context owning the driver, the handler (closure) and the exception (value),
 * which the context reports to the cycle collector while the handler is
 * suspended, as the frame of Revolt's error callback closure does. */
static void eventloop_run_error_handler(eventloop_fiber_context *ctx)
{
	eventloop_driver *d;
	zval *handler = &ctx->closure, retval, arg;

	if (Z_TYPE(ctx->driver) != IS_OBJECT || Z_TYPE(ctx->closure) != IS_OBJECT || Z_TYPE(ctx->value) != IS_OBJECT) {
		return;
	}
	d = eventloop_driver_from_obj(Z_OBJ(ctx->driver));

	ZVAL_COPY(&arg, &ctx->value);
	ZVAL_UNDEF(&retval);
	EVENTLOOP_CTX_PIN_BEGIN(ctx, handler);
	eventloop_call_closure(handler, &retval, 1, &arg);
	EVENTLOOP_CTX_PIN_END(ctx);
	zval_ptr_dtor(&retval);
	zval_ptr_dtor(&arg);

	if (EG(exception) && !eventloop_exception_is_unwind()) {
		zend_object *thrown = eventloop_take_exception();
		zval payload;

		if (instanceof_function(thrown->ce, eventloop_uncaught_throwable_ce)) {
			ZVAL_OBJ_COPY(&payload, thrown);
		} else {
			eventloop_uncaught_throwable_create(&payload, true, handler, thrown);
		}
		OBJ_RELEASE(thrown);

		if (!EG(exception)) {
			eventloop_set_interrupt(d, true, &payload);
		}
		zval_ptr_dtor(&payload);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_CallbackFiber, runErrorHandler)
{
	eventloop_fiber_context *ctx = eventloop_fiber_context_from_obj(Z_OBJ_P(ZEND_THIS));

	EVENTLOOP_PARSE_PARAMETERS_NONE();

	if (!eventloop_context_owner(Z_OBJ_P(ZEND_THIS), EVENTLOOP_CONTEXT_ERROR_HANDLER, "runErrorHandler")
		|| !eventloop_context_enter_fiber_body(ctx, "runErrorHandler")) {
		RETURN_THROWS();
	}

	EVENTLOOP_REPORT_PINNED_THIS_BEGIN();
	eventloop_run_error_handler(ctx);
	EVENTLOOP_REPORT_PINNED_THIS_END();
	ctx->running = false;
}

/* TracingDriver's wrapper of defer() and delay() callbacks, bound to a context
 * owning the TracingDriver (driver) and the wrapped closure:
 * function (...$args) use ($closure) { $this->cancel($args[0]); return $closure(...$args); } */
ZEND_METHOD(Kinetis_EventLoop_Internal_CallbackFiber, invokeWrapped)
{
	eventloop_fiber_context *ctx = eventloop_fiber_context_from_obj(Z_OBJ_P(ZEND_THIS));
	zval *args;
	uint32_t argc;
	zend_string *id;

	ZEND_PARSE_PARAMETERS_START(0, -1)
		Z_PARAM_VARIADIC('*', args, argc)
	ZEND_PARSE_PARAMETERS_END();

	if (!eventloop_context_owner(Z_OBJ_P(ZEND_THIS), EVENTLOOP_CONTEXT_TRACING_WRAPPER, "invokeWrapped")) {
		RETURN_THROWS();
	}
	if (Z_TYPE(ctx->closure) != IS_OBJECT) {
		return;
	}

	if (argc < 1 || Z_TYPE(args[0]) != IS_STRING) {
		zend_throw_error(NULL, "Missing callback identifier");
		RETURN_THROWS();
	}

	id = zend_string_copy(Z_STR(args[0]));
	eventloop_tracing_cancel_callback(Z_OBJ(ctx->driver), id);
	zend_string_release(id);

	if (!EG(exception)) {
		EVENTLOOP_CTX_PIN_BEGIN(ctx, &ctx->closure);
		eventloop_call_closure(&ctx->closure, return_value, argc, args);
		EVENTLOOP_CTX_PIN_END(ctx);
	}
}
/* }}} */

/* Revolt's run() refuses a loop whose fiber is already running: here, one
 * that is on the stack (d->in_loop). */
static bool eventloop_driver_check_not_running(eventloop_driver *d)
{
	if (EXPECTED(!d->in_loop)) {
		return true;
	}

	zend_throw_error(NULL, "The event loop is already running");
	return false;
}

/* {{{ $runCallback: runs the loop until it returns an interrupt or ends,
 * then collects cycles and runs it again while that freed something and the
 * loop was not stopped. result receives the interrupt (is_throw: thrown) or
 * stays UNDEF. Returns false if an exception was thrown. */
bool eventloop_driver_run_callback(eventloop_driver *d, zval *result, bool *is_throw)
{
	ZVAL_UNDEF(result);
	*is_throw = false;

	if (!eventloop_driver_check_not_running(d)) {
		return false;
	}

	do {
		eventloop_loop_step step = eventloop_loop_run_in_place(d);

		if (step == EVENTLOOP_STEP_EXCEPTION) {
			return false;
		}

		if (step == EVENTLOOP_STEP_INTERRUPT) {
			ZVAL_COPY_VALUE(result, &d->interrupt);
			ZVAL_UNDEF(&d->interrupt);
			*is_throw = d->interrupt_throw;
			return true;
		}
	} while (zend_gc_collect_cycles() && !d->stopped);

	return true;
}
/* }}} */

/* {{{ Driver operations */
void eventloop_driver_run(eventloop_driver *d)
{
	zval result;
	bool is_throw;

	if (!eventloop_driver_check_not_running(d)) {
		return;
	}

	if (eventloop_current_fiber()) {
		zend_throw_error(NULL, "Can't call Kinetis\\EventLoop\\Internal\\AbstractDriver::run() within a fiber (i.e., outside of {main})");
		return;
	}

	if (!eventloop_driver_run_callback(d, &result, &is_throw)) {
		return;
	}

	if (Z_TYPE(result) != IS_UNDEF) {
		if (is_throw) {
			zend_throw_exception_object(&result);
			return;
		}

		zval_ptr_dtor(&result);
		zend_throw_error(NULL,
			"Interrupt from event loop must throw an exception: Kinetis\\EventLoop\\Internal\\DriverSuspension::{closure}");
	}
}

void eventloop_driver_stop(eventloop_driver *d)
{
	d->stopped = true;
}

bool eventloop_driver_is_running(eventloop_driver *d)
{
	return d->phase != EVENTLOOP_PHASE_IDLE;
}

void eventloop_driver_queue(eventloop_driver *d, zval *closure, uint32_t argc, zval *args)
{
	eventloop_mtq_push(d, closure, argc, args);
}

/* Revolt queues static fn () => $fiber->resume($value): a typed entry here,
 * run by eventloop_invoke_microtasks() without a closure or an arguments array. */
void eventloop_driver_queue_resume(eventloop_driver *d, zend_object *fiber, zval *value)
{
	eventloop_microtask *mt = eventloop_mtq_reserve(d);

	if (!mt) {
		return;
	}

	mt->kind = EVENTLOOP_MT_RESUME;
	ZVAL_OBJ_COPY(&mt->closure, fiber);
	ZVAL_COPY(&mt->args, value);
	d->mtq_count++;
}

static void eventloop_driver_register(eventloop_driver *d, eventloop_cb *cb, HashTable *queue)
{
	zend_hash_add_new_ptr(&d->callbacks, cb->id, cb);
	eventloop_cb_table_put(queue, cb);
}

zend_string *eventloop_driver_defer(eventloop_driver *d, zval *closure)
{
	eventloop_cb *cb = eventloop_cb_create(EVENTLOOP_CB_DEFER, eventloop_callback_id(d), closure);

	eventloop_driver_register(d, cb, &d->enable_defer_queue);

	return zend_string_copy(cb->id);
}

zend_string *eventloop_driver_delay(eventloop_driver *d, double delay, zval *closure, bool repeat)
{
	eventloop_cb *cb;

	/* NaN is rejected as well: it would corrupt the timer queue ordering. */
	if (delay < 0 || isnan(delay)) {
		zend_throw_error(NULL, repeat
			? "Interval must be greater than or equal to zero"
			: "Delay must be greater than or equal to zero");
		return NULL;
	}

	cb = eventloop_cb_create(repeat ? EVENTLOOP_CB_REPEAT : EVENTLOOP_CB_DELAY, eventloop_callback_id(d), closure);
	cb->interval = delay;
	cb->expiration = eventloop_now() + delay;

	eventloop_driver_register(d, cb, &d->enable_queue);

	return zend_string_copy(cb->id);
}

zend_string *eventloop_driver_on_stream(eventloop_driver *d, zval *stream, zval *closure, eventloop_cb_type type)
{
	eventloop_cb *cb = eventloop_cb_create(type, eventloop_callback_id(d), closure);

	ZVAL_COPY(&cb->stream, stream);

	eventloop_driver_register(d, cb, &d->enable_queue);

	return zend_string_copy(cb->id);
}

zend_string *eventloop_driver_on_signal(eventloop_driver *d, zend_long signal, zval *closure)
{
	eventloop_cb *cb;

	if (d->backend == &eventloop_stream_select_backend) {
		extern bool eventloop_stream_select_signal_handling(eventloop_driver *d);
		if (!eventloop_stream_select_signal_handling(d)) {
			eventloop_throw_unsupported_feature("Signal handling requires the pcntl extension");
			return NULL;
		}
	}
#ifdef PHP_WIN32
	else if (d->backend == &eventloop_native_backend) {
		eventloop_throw_unsupported_feature("Signal handling is not supported on Windows");
		return NULL;
	}
#endif

	cb = eventloop_cb_create(EVENTLOOP_CB_SIGNAL, eventloop_callback_id(d), closure);
	cb->signal = signal;

	eventloop_driver_register(d, cb, &d->enable_queue);

	return zend_string_copy(cb->id);
}

bool eventloop_driver_enable(eventloop_driver *d, zend_string *id)
{
	eventloop_cb *cb = eventloop_driver_find_or_throw(d, id);

	if (!cb) {
		return false;
	}

	if (cb->enabled) {
		return true; /* Callback already enabled. */
	}

	cb->enabled = true;

	if (cb->type == EVENTLOOP_CB_DEFER) {
		eventloop_cb_table_put(&d->enable_defer_queue, cb);
	} else if (EVENTLOOP_CB_IS_TIMER(cb)) {
		cb->expiration = eventloop_now() + cb->interval;
		eventloop_cb_table_put(&d->enable_queue, cb);
	} else {
		eventloop_cb_table_put(&d->enable_queue, cb);
	}

	return true;
}

void eventloop_driver_disable(eventloop_driver *d, zend_string *id)
{
	eventloop_cb *cb = eventloop_driver_find(d, id);

	if (!cb || !cb->enabled) {
		return;
	}

	cb->enabled = false;
	cb->invokable = false;

	eventloop_cb_addref(cb);

	if (cb->type == EVENTLOOP_CB_DEFER) {
		/* Callback was only queued to be enabled. */
		zend_hash_del(&d->enable_defer_queue, cb->id);
	} else if (zend_hash_exists(&d->enable_queue, cb->id)) {
		/* Callback was only queued to be enabled. */
		zend_hash_del(&d->enable_queue, cb->id);
	} else {
		d->backend->deactivate(d, cb);
	}

	eventloop_cb_release(cb);
}

void eventloop_driver_cancel(eventloop_driver *d, zend_string *id)
{
	zend_string *key = zend_string_copy(id);

	eventloop_driver_disable(d, key);
	zend_hash_del(&d->callbacks, key);
	zend_string_release(key);
}

bool eventloop_driver_reference(eventloop_driver *d, zend_string *id)
{
	eventloop_cb *cb = eventloop_driver_find_or_throw(d, id);

	if (!cb) {
		return false;
	}

	cb->referenced = true;
	return true;
}

void eventloop_driver_unreference(eventloop_driver *d, zend_string *id)
{
	eventloop_cb *cb = eventloop_driver_find(d, id);

	if (cb) {
		cb->referenced = false;
	}
}

void eventloop_driver_get_suspension(eventloop_driver *d, zval *return_value)
{
	zend_object *fiber = eventloop_current_fiber();
	/* Use the {main} key in case of {main}, which can be unset by
	 * DriverSuspension after an uncaught exception. */
	zend_object *key = fiber ? fiber : Z_OBJ(d->main_key);
	zval *entry = zend_hash_index_find(&d->suspensions, zend_object_to_weakref_key(key));

	if (entry) {
		/* Entries exist only for live suspensions (see eventloop_suspension_free_object()). */
		ZVAL_OBJ_COPY(return_value, (zend_object *)Z_PTR_P(entry));
		return;
	}

	eventloop_suspension_create(return_value, d, key);
}

/* handler NULL removes it. */
void eventloop_driver_set_error_handler(eventloop_driver *d, zend_object *handler)
{
	zval old;

	ZVAL_COPY_VALUE(&old, &d->error_handler);
	if (handler) {
		ZVAL_OBJ_COPY(&d->error_handler, handler);
	} else {
		ZVAL_NULL(&d->error_handler);
	}
	zval_ptr_dtor(&old);
}

void eventloop_driver_get_identifiers(eventloop_driver *d, zval *return_value)
{
	zend_string *id;

	array_init_size(return_value, zend_hash_num_elements(&d->callbacks));
	ZEND_HASH_FOREACH_STR_KEY(&d->callbacks, id) {
		zval zv;
		ZVAL_STR_COPY(&zv, id);
		zend_hash_next_index_insert_new(Z_ARRVAL_P(return_value), &zv);
	} ZEND_HASH_FOREACH_END();
}

static zend_always_inline eventloop_cb_type eventloop_cb_public_type(eventloop_cb *cb)
{
	return (eventloop_cb_type)cb->type;
}

static void eventloop_driver_debug_info(eventloop_driver *d, zval *return_value)
{
	eventloop_cb *cb;

	array_init_size(return_value, zend_hash_num_elements(&d->callbacks));
	ZEND_HASH_FOREACH_PTR(&d->callbacks, cb) {
		zval info;

		array_init_size(&info, 3);
		add_assoc_zval(&info, "type", eventloop_callback_type_case(eventloop_cb_public_type(cb)));
		Z_TRY_ADDREF_P(eventloop_callback_type_case(eventloop_cb_public_type(cb)));
		add_assoc_bool(&info, "enabled", cb->enabled);
		add_assoc_bool(&info, "referenced", cb->referenced);
		zend_hash_update(Z_ARRVAL_P(return_value), cb->id, &info);
	} ZEND_HASH_FOREACH_END();
}
/* }}} */

/* {{{ Object handlers */

/* Defensive, not required (see struct _eventloop_driver): the suspensions table
 * sits right before the object, where zend_weakmap has its HashTable. */
typedef char eventloop_driver_suspensions_layout[
	(offsetof(eventloop_driver, std) == offsetof(eventloop_driver, suspensions) + sizeof(HashTable)) ? 1 : -1];

static zend_object *eventloop_driver_create_object(zend_class_entry *ce)
{
	eventloop_driver *d = zend_object_alloc(sizeof(eventloop_driver), ce);

	zend_object_std_init(&d->std, ce);
	object_properties_init(&d->std, ce);
	d->std.handlers = &eventloop_driver_handlers;

	d->backend = NULL;
	d->backend_data = NULL;
	zend_hash_init(&d->callbacks, 8, NULL, eventloop_cb_table_dtor, 0);
	zend_hash_init(&d->enable_queue, 8, NULL, eventloop_cb_table_dtor, 0);
	zend_hash_init(&d->enable_defer_queue, 8, NULL, eventloop_cb_table_dtor, 0);
	d->callback_queue = NULL;
	d->cbq_head = d->cbq_count = d->cbq_capacity = 0;
	d->microtasks = NULL;
	d->mtq_head = d->mtq_count = d->mtq_capacity = 0;
	eventloop_timer_queue_init(&d->timers);
	d->next_id = zend_string_init("a", 1, 0);
	ZVAL_UNDEF(&d->callback_fiber);
	d->spare_fibers = NULL;
	d->spare_count = d->spare_capacity = 0;
	ZVAL_NULL(&d->error_handler);
	ZVAL_UNDEF(&d->interrupt);
	d->interrupt_throw = false;
	d->phase = EVENTLOOP_PHASE_IDLE;
	d->tick_blocking = false;
	d->in_loop = false;
	ZVAL_UNDEF(&d->marker);
	ZVAL_UNDEF(&d->main_key);
	zend_hash_init(&d->suspensions, 8, NULL, eventloop_suspension_registry_dtor, 0);
	d->idle = false;
	d->stopped = false;
	d->initialized = false;
	d->gc_epoch = 0;

	return &d->std;
}

static zend_function *eventloop_driver_get_constructor(zend_object *object)
{
	if (object->ce->type != ZEND_INTERNAL_CLASS) {
		zend_throw_error(NULL, "%s cannot be extended outside of the kinetis_eventloop extension",
			ZSTR_VAL(eventloop_abstract_driver_ce->name));
		return NULL;
	}

	return zend_std_get_constructor(object);
}

static void eventloop_driver_dtor_object(zend_object *object)
{
	eventloop_driver *d = eventloop_driver_from_obj(object);

	zend_objects_destroy_object(object);

	if (d->initialized && d->backend->destruct) {
		d->backend->destruct(d);
	}
}

static void eventloop_driver_free_object(zend_object *object)
{
	eventloop_driver *d = eventloop_driver_from_obj(object);
	uint32_t i;

	/* Before main_key goes: the entries name their key objects. */
	eventloop_suspension_registry_clear(d);

	if (d->backend && d->backend->free) {
		d->backend->free(d);
	}
	d->backend_data = NULL;

	eventloop_timer_queue_destroy(&d->timers);

	while (d->cbq_count > 0) {
		eventloop_cb_release(eventloop_cbq_shift(d));
	}
	if (d->callback_queue) {
		efree(d->callback_queue);
		d->callback_queue = NULL;
	}

	for (i = 0; i < d->mtq_count; i++) {
		eventloop_microtask *mt = &d->microtasks[(d->mtq_head + i) % d->mtq_capacity];
		zval_ptr_dtor(&mt->closure);
		zval_ptr_dtor(&mt->args);
	}
	d->mtq_count = 0;
	if (d->microtasks) {
		efree(d->microtasks);
		d->microtasks = NULL;
	}

	zend_hash_destroy(&d->enable_queue);
	zend_hash_destroy(&d->enable_defer_queue);
	zend_hash_destroy(&d->callbacks);

	zend_string_release(d->next_id);

	zval_ptr_dtor(&d->callback_fiber);
	while (d->spare_count > 0) {
		zval_ptr_dtor(&d->spare_fibers[--d->spare_count]);
	}
	if (d->spare_fibers) {
		efree(d->spare_fibers);
		d->spare_fibers = NULL;
	}
	zval_ptr_dtor(&d->error_handler);
	zval_ptr_dtor(&d->interrupt);
	zval_ptr_dtor(&d->marker);
	zval_ptr_dtor(&d->main_key);

	zend_object_std_dtor(object);
}

static void eventloop_gc_add_cb(zend_get_gc_buffer *buf, eventloop_cb *cb, uint32_t epoch)
{
	if (cb->gc_epoch != epoch) {
		cb->gc_epoch = epoch;
		zend_get_gc_buffer_add_zval(buf, &cb->closure);
	}
}

static HashTable *eventloop_driver_get_gc(zend_object *object, zval **table, int *n)
{
	eventloop_driver *d = eventloop_driver_from_obj(object);
	zend_get_gc_buffer *buf = zend_get_gc_buffer_create();
	uint32_t epoch = ++d->gc_epoch;
	eventloop_cb *cb;
	uint32_t i;

	zend_get_gc_buffer_add_zval(buf, &d->callback_fiber);
	for (i = 0; i < d->spare_count; i++) {
		zend_get_gc_buffer_add_zval(buf, &d->spare_fibers[i]);
	}
	zend_get_gc_buffer_add_zval(buf, &d->error_handler);
	zend_get_gc_buffer_add_zval(buf, &d->interrupt);
	zend_get_gc_buffer_add_zval(buf, &d->marker);
	zend_get_gc_buffer_add_zval(buf, &d->main_key);

	ZEND_HASH_FOREACH_PTR(&d->callbacks, cb) {
		eventloop_gc_add_cb(buf, cb, epoch);
	} ZEND_HASH_FOREACH_END();

	ZEND_HASH_FOREACH_PTR(&d->enable_queue, cb) {
		eventloop_gc_add_cb(buf, cb, epoch);
	} ZEND_HASH_FOREACH_END();

	ZEND_HASH_FOREACH_PTR(&d->enable_defer_queue, cb) {
		eventloop_gc_add_cb(buf, cb, epoch);
	} ZEND_HASH_FOREACH_END();

	for (i = 0; i < d->cbq_count; i++) {
		eventloop_gc_add_cb(buf, d->callback_queue[(d->cbq_head + i) % d->cbq_capacity], epoch);
	}

	eventloop_timer_queue_gc(&d->timers, buf, epoch);

	for (i = 0; i < d->mtq_count; i++) {
		eventloop_microtask *mt = &d->microtasks[(d->mtq_head + i) % d->mtq_capacity];
		zend_get_gc_buffer_add_zval(buf, &mt->closure);
		zend_get_gc_buffer_add_zval(buf, &mt->args);
	}

	if (d->backend && d->backend->get_gc) {
		d->backend->get_gc(d, buf);
	}

	zend_get_gc_buffer_use(buf, table, n);

	return zend_std_get_properties(object);
}
/* }}} */

/* {{{ Construction */
static bool eventloop_driver_construct(eventloop_driver *d, const eventloop_backend *backend)
{
	if (d->initialized) {
		zend_throw_error(NULL, "Cannot call constructor twice");
		return false;
	}

	d->backend = backend;

	object_init(&d->marker);
	object_init(&d->main_key);

	eventloop_create_callback_fiber(d);

	if (EG(exception)) {
		return false;
	}

	if (backend->init && !backend->init(d)) {
		return false;
	}

	d->initialized = true;
	return true;
}

static const eventloop_backend *eventloop_backend_for_ce(zend_class_entry *ce)
{
	if (ce == eventloop_native_driver_ce) {
		return &eventloop_native_backend;
	}
	if (ce == eventloop_stream_select_driver_ce) {
		return &eventloop_stream_select_backend;
	}
	return NULL;
}

bool eventloop_driver_create(zval *out, zend_class_entry *ce)
{
	const eventloop_backend *backend = eventloop_backend_for_ce(ce);

	ZEND_ASSERT(backend);

	object_init_ex(out, ce);
	if (!eventloop_driver_construct(eventloop_driver_from_obj(Z_OBJ_P(out)), backend)) {
		zval_ptr_dtor(out);
		ZVAL_UNDEF(out);
		return false;
	}

	return true;
}

/* The temporary driver EventLoop::setDriver() installs while collecting garbage. */
bool eventloop_driver_create_gc_dummy(zval *out)
{
	object_init_ex(out, eventloop_native_driver_ce);
	if (!eventloop_driver_construct(eventloop_driver_from_obj(Z_OBJ_P(out)), &eventloop_gc_dummy_backend)) {
		zval_ptr_dtor(out);
		ZVAL_UNDEF(out);
		return false;
	}

	return true;
}

static void eventloop_gc_dummy_activate(eventloop_driver *d, eventloop_cb *cb)
{
	zend_throw_error(NULL, "Can't activate callback during garbage collection.");
}

static void eventloop_gc_dummy_deactivate(eventloop_driver *d, eventloop_cb *cb)
{
	/* do nothing */
}

static void eventloop_gc_dummy_dispatch(eventloop_driver *d, bool blocking)
{
	zend_throw_error(NULL, "Can't dispatch during garbage collection.");
}

const eventloop_backend eventloop_gc_dummy_backend = {
	"gc",
	NULL,
	NULL,
	NULL,
	eventloop_gc_dummy_activate,
	eventloop_gc_dummy_deactivate,
	eventloop_gc_dummy_dispatch,
	NULL,
	NULL,
};
/* }}} */

/* {{{ Methods */
#define EVENTLOOP_DRIVER_FETCH(d) \
	eventloop_driver *d = eventloop_driver_from_obj(Z_OBJ_P(ZEND_THIS)); \
	if (UNEXPECTED(!d->initialized)) { \
		zend_throw_error(NULL, "%s has not been constructed", ZSTR_VAL(Z_OBJCE_P(ZEND_THIS)->name)); \
		RETURN_THROWS(); \
	}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, __construct)
{
	eventloop_driver *d = eventloop_driver_from_obj(Z_OBJ_P(ZEND_THIS));
	const eventloop_backend *backend;

	EVENTLOOP_PARSE_PARAMETERS_NONE();

	backend = eventloop_backend_for_ce(Z_OBJCE_P(ZEND_THIS));
	if (!backend) {
		zend_throw_error(NULL, "%s cannot be extended outside of the kinetis_eventloop extension",
			ZSTR_VAL(eventloop_abstract_driver_ce->name));
		RETURN_THROWS();
	}

	eventloop_driver_construct(d, backend);
}

ZEND_METHOD(Kinetis_EventLoop_Driver_NativeDriver, __construct)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	eventloop_driver_construct(eventloop_driver_from_obj(Z_OBJ_P(ZEND_THIS)), &eventloop_native_backend);
}

ZEND_METHOD(Kinetis_EventLoop_Driver_StreamSelectDriver, __construct)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	eventloop_driver_construct(eventloop_driver_from_obj(Z_OBJ_P(ZEND_THIS)), &eventloop_stream_select_backend);
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, run)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	{
		EVENTLOOP_DRIVER_FETCH(d);
		eventloop_driver_run(d);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, stop)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	{
		EVENTLOOP_DRIVER_FETCH(d);
		eventloop_driver_stop(d);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, isRunning)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	{
		EVENTLOOP_DRIVER_FETCH(d);
		RETURN_BOOL(eventloop_driver_is_running(d));
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, queue)
{
	zval *closure, *args = NULL;
	uint32_t argc = 0;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_OBJECT_OF_CLASS(closure, zend_ce_closure)
		Z_PARAM_VARIADIC('*', args, argc)
	ZEND_PARSE_PARAMETERS_END();

	{
		EVENTLOOP_DRIVER_FETCH(d);
		eventloop_driver_queue(d, closure, argc, args);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, defer)
{
	EVENTLOOP_CB_ARGS(args, EVENTLOOP_CB_DEFER);

	{
		EVENTLOOP_DRIVER_FETCH(d);
		RETURN_STR(eventloop_driver_defer(d, args.closure));
	}
}

static void eventloop_driver_timer_method(INTERNAL_FUNCTION_PARAMETERS, bool repeat)
{
	zend_string *id;
	EVENTLOOP_CB_ARGS(args, repeat ? EVENTLOOP_CB_REPEAT : EVENTLOOP_CB_DELAY);

	{
		EVENTLOOP_DRIVER_FETCH(d);
		id = eventloop_driver_delay(d, args.subject.seconds, args.closure, repeat);
		if (!id) {
			RETURN_THROWS();
		}
		RETURN_STR(id);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, delay)
{
	eventloop_driver_timer_method(INTERNAL_FUNCTION_PARAM_PASSTHRU, false);
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, repeat)
{
	eventloop_driver_timer_method(INTERNAL_FUNCTION_PARAM_PASSTHRU, true);
}

static void eventloop_driver_stream_method(INTERNAL_FUNCTION_PARAMETERS, eventloop_cb_type type)
{
	EVENTLOOP_CB_ARGS(args, type);

	{
		EVENTLOOP_DRIVER_FETCH(d);
		RETURN_STR(eventloop_driver_on_stream(d, args.subject.stream, args.closure, type));
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, onReadable)
{
	eventloop_driver_stream_method(INTERNAL_FUNCTION_PARAM_PASSTHRU, EVENTLOOP_CB_READABLE);
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, onWritable)
{
	eventloop_driver_stream_method(INTERNAL_FUNCTION_PARAM_PASSTHRU, EVENTLOOP_CB_WRITABLE);
}

static void eventloop_driver_signal_method(INTERNAL_FUNCTION_PARAMETERS)
{
	zend_string *id;
	EVENTLOOP_CB_ARGS(args, EVENTLOOP_CB_SIGNAL);

	{
		EVENTLOOP_DRIVER_FETCH(d);
		id = eventloop_driver_on_signal(d, args.subject.signal, args.closure);
		if (!id) {
			RETURN_THROWS();
		}
		RETURN_STR(id);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, onSignal)
{
	eventloop_driver_signal_method(INTERNAL_FUNCTION_PARAM_PASSTHRU);
}

ZEND_METHOD(Kinetis_EventLoop_Driver_StreamSelectDriver, onSignal)
{
	eventloop_driver_signal_method(INTERNAL_FUNCTION_PARAM_PASSTHRU);
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, enable)
{
	zend_string *id;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_STR(id)
	ZEND_PARSE_PARAMETERS_END();

	{
		EVENTLOOP_DRIVER_FETCH(d);
		if (!eventloop_driver_enable(d, id)) {
			RETURN_THROWS();
		}
		RETURN_STR_COPY(id);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, cancel)
{
	zend_string *id;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_STR(id)
	ZEND_PARSE_PARAMETERS_END();

	{
		EVENTLOOP_DRIVER_FETCH(d);
		eventloop_driver_cancel(d, id);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, disable)
{
	zend_string *id;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_STR(id)
	ZEND_PARSE_PARAMETERS_END();

	{
		EVENTLOOP_DRIVER_FETCH(d);
		eventloop_driver_disable(d, id);
		RETURN_STR_COPY(id);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, reference)
{
	zend_string *id;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_STR(id)
	ZEND_PARSE_PARAMETERS_END();

	{
		EVENTLOOP_DRIVER_FETCH(d);
		if (!eventloop_driver_reference(d, id)) {
			RETURN_THROWS();
		}
		RETURN_STR_COPY(id);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, unreference)
{
	zend_string *id;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_STR(id)
	ZEND_PARSE_PARAMETERS_END();

	{
		EVENTLOOP_DRIVER_FETCH(d);
		eventloop_driver_unreference(d, id);
		RETURN_STR_COPY(id);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, getSuspension)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	{
		EVENTLOOP_DRIVER_FETCH(d);
		eventloop_driver_get_suspension(d, return_value);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, setErrorHandler)
{
	zend_object *handler;

	/* ?Closure: NULL removes the handler. */
	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_OBJ_OF_CLASS_OR_NULL(handler, zend_ce_closure)
	ZEND_PARSE_PARAMETERS_END();

	{
		EVENTLOOP_DRIVER_FETCH(d);
		eventloop_driver_set_error_handler(d, handler);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, getErrorHandler)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	{
		EVENTLOOP_DRIVER_FETCH(d);
		RETURN_COPY(&d->error_handler);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Driver_NativeDriver, getHandle)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	RETURN_NULL();
}

ZEND_METHOD(Kinetis_EventLoop_Driver_StreamSelectDriver, getHandle)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	RETURN_NULL();
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, __debugInfo)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	{
		EVENTLOOP_DRIVER_FETCH(d);
		eventloop_driver_debug_info(d, return_value);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, getIdentifiers)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	{
		EVENTLOOP_DRIVER_FETCH(d);
		eventloop_driver_get_identifiers(d, return_value);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, getType)
{
	zend_string *id;
	eventloop_cb *cb;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_STR(id)
	ZEND_PARSE_PARAMETERS_END();

	{
		EVENTLOOP_DRIVER_FETCH(d);
		cb = eventloop_driver_find_or_throw(d, id);
		if (!cb) {
			RETURN_THROWS();
		}
		RETURN_COPY(eventloop_callback_type_case(eventloop_cb_public_type(cb)));
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, isEnabled)
{
	zend_string *id;
	eventloop_cb *cb;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_STR(id)
	ZEND_PARSE_PARAMETERS_END();

	{
		EVENTLOOP_DRIVER_FETCH(d);
		cb = eventloop_driver_find_or_throw(d, id);
		if (!cb) {
			RETURN_THROWS();
		}
		RETURN_BOOL(cb->enabled);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, isReferenced)
{
	zend_string *id;
	eventloop_cb *cb;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_STR(id)
	ZEND_PARSE_PARAMETERS_END();

	{
		EVENTLOOP_DRIVER_FETCH(d);
		cb = eventloop_driver_find_or_throw(d, id);
		if (!cb) {
			RETURN_THROWS();
		}
		RETURN_BOOL(cb->referenced);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, __serialize)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	zend_throw_error(NULL, "%s does not support serialization", ZSTR_VAL(eventloop_abstract_driver_ce->name));
}

ZEND_METHOD(Kinetis_EventLoop_Internal_AbstractDriver, __unserialize)
{
	HashTable *data;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_ARRAY_HT(data)
	ZEND_PARSE_PARAMETERS_END();

	(void)data;
	zend_throw_error(NULL, "%s does not support deserialization", ZSTR_VAL(eventloop_abstract_driver_ce->name));
}

ZEND_METHOD(Kinetis_EventLoop_Driver_NativeDriver, isSupported)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	RETURN_TRUE;
}

ZEND_METHOD(Kinetis_EventLoop_Driver_NativeDriver, getBackend)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	{
		EVENTLOOP_DRIVER_FETCH(d);
		if (d->backend->backend_name) {
			RETURN_STR(d->backend->backend_name(d));
		}
		RETURN_STRING(d->backend->name);
	}
}

/* Drivers that revolt/event-loop backs with other extensions. */
static void eventloop_unsupported_driver(zend_class_entry *ce)
{
	zend_throw_error(NULL,
		"%s is not provided by the kinetis_eventloop extension; use Kinetis\\EventLoop\\Driver\\NativeDriver or Kinetis\\EventLoop\\DriverFactory",
		ZSTR_VAL(ce->name));
}

#define EVENTLOOP_UNSUPPORTED_DRIVER(name) \
	ZEND_METHOD(Kinetis_EventLoop_Driver_##name, isSupported) \
	{ \
		EVENTLOOP_PARSE_PARAMETERS_NONE(); \
		RETURN_FALSE; \
	} \
	ZEND_METHOD(Kinetis_EventLoop_Driver_##name, __construct) \
	{ \
		EVENTLOOP_PARSE_PARAMETERS_NONE(); \
		eventloop_unsupported_driver(Z_OBJCE_P(ZEND_THIS)); \
	}

EVENTLOOP_UNSUPPORTED_DRIVER(EvDriver)
EVENTLOOP_UNSUPPORTED_DRIVER(EventDriver)
EVENTLOOP_UNSUPPORTED_DRIVER(UvDriver)
EVENTLOOP_UNSUPPORTED_DRIVER(IoPollDriver)
/* }}} */

void eventloop_driver_minit(void)
{
	memcpy(&eventloop_driver_handlers, zend_get_std_object_handlers(), sizeof(zend_object_handlers));
	eventloop_driver_handlers.offset = offsetof(eventloop_driver, std);
	eventloop_driver_handlers.free_obj = eventloop_driver_free_object;
	eventloop_driver_handlers.dtor_obj = eventloop_driver_dtor_object;
	eventloop_driver_handlers.get_gc = eventloop_driver_get_gc;
	eventloop_driver_handlers.get_constructor = eventloop_driver_get_constructor;
	eventloop_driver_handlers.clone_obj = NULL;

	eventloop_abstract_driver_ce->create_object = eventloop_driver_create_object;
	eventloop_abstract_driver_ce->default_object_handlers = &eventloop_driver_handlers;

	memcpy(&eventloop_fiber_context_handlers, zend_get_std_object_handlers(), sizeof(zend_object_handlers));
	eventloop_fiber_context_handlers.offset = offsetof(eventloop_fiber_context, std);
	eventloop_fiber_context_handlers.free_obj = eventloop_fiber_context_free_object;
	eventloop_fiber_context_handlers.get_gc = eventloop_fiber_context_get_gc;
	eventloop_fiber_context_handlers.get_constructor = eventloop_fiber_context_get_constructor;
	eventloop_fiber_context_handlers.clone_obj = NULL;

	eventloop_callback_fiber_ce->create_object = eventloop_fiber_context_create_object;
	eventloop_callback_fiber_ce->default_object_handlers = &eventloop_fiber_context_handlers;
}
