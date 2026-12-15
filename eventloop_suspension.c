/*
 * Copyright (c) 2026 Alon Noy
 *
 * Kinetis\EventLoop\Internal\DriverSuspension: a port of revolt/event-loop's
 * implementation of the Kinetis\EventLoop\Suspension interface.
 */

#include "php_kinetis_eventloop.h"

#include "zend_smart_str.h"
#include "zend_weakrefs.h"

bool eventloop_driver_run_callback(eventloop_driver *d, zval *result, bool *is_throw);
void eventloop_driver_set_interrupt(eventloop_driver *d, bool is_throw, zval *payload);

typedef struct _eventloop_suspension {
	zval driver;          /* Owning driver (replaces the run/queue/interrupt closures) */
	zval suspended_fiber; /* NULL or Fiber */
	zval error;           /* NULL or Error */
	/* $fiberRef: the suspension's fiber, weak. Set while the suspension is
	 * in the driver's suspensions table under it: the engine removes the
	 * entry when the fiber is freed, and eventloop_suspension_registry_dtor()
	 * clears this. NULL for {main}. */
	zend_object *fiber;
	bool registered;      /* In the driver's suspensions table */
	bool pending;
	bool dead_main;
	zend_object std;
} eventloop_suspension;

static zend_object_handlers eventloop_suspension_handlers;

static zend_always_inline eventloop_suspension *eventloop_suspension_from_obj(zend_object *obj)
{
	return (eventloop_suspension *)((char *)obj - offsetof(eventloop_suspension, std));
}

static zend_object *eventloop_suspension_create_object(zend_class_entry *ce)
{
	eventloop_suspension *s = zend_object_alloc(sizeof(eventloop_suspension), ce);

	zend_object_std_init(&s->std, ce);
	object_properties_init(&s->std, ce);
	s->std.handlers = &eventloop_suspension_handlers;

	ZVAL_UNDEF(&s->driver);
	ZVAL_NULL(&s->suspended_fiber);
	ZVAL_NULL(&s->error);
	s->fiber = NULL;
	s->registered = false;
	s->pending = false;
	s->dead_main = false;

	return &s->std;
}

static void eventloop_suspension_free_object(zend_object *obj)
{
	eventloop_suspension *s = eventloop_suspension_from_obj(obj);

	/* First, while nothing has been released: releasing the members may
	 * destroy the fiber, whose finally blocks may call getSuspension(). The
	 * driver is alive while it holds the entry (its free_obj clears the table). */
	if (s->registered) {
		eventloop_driver *d = eventloop_driver_from_obj(Z_OBJ(s->driver));

		zend_weakrefs_hash_del(&d->suspensions, s->fiber ? s->fiber : Z_OBJ(d->main_key));
		ZEND_ASSERT(!s->registered);
	}

	zval_ptr_dtor(&s->driver);
	zval_ptr_dtor(&s->suspended_fiber);
	zval_ptr_dtor(&s->error);

	zend_object_std_dtor(obj);
}

static HashTable *eventloop_suspension_get_gc(zend_object *obj, zval **table, int *n)
{
	eventloop_suspension *s = eventloop_suspension_from_obj(obj);
	zend_get_gc_buffer *buf = zend_get_gc_buffer_create();

	zend_get_gc_buffer_add_zval(buf, &s->driver);
	zend_get_gc_buffer_add_zval(buf, &s->suspended_fiber);
	zend_get_gc_buffer_add_zval(buf, &s->error);
	zend_get_gc_buffer_use(buf, table, n);

	return zend_std_get_properties(obj);
}

static zend_function *eventloop_suspension_get_constructor(zend_object *obj)
{
	zend_throw_error(NULL, "Cannot directly construct %s, use Kinetis\\EventLoop::getSuspension()",
		ZSTR_VAL(obj->ce->name));
	return NULL;
}

/* Creates the suspension of the current fiber (key: the fiber, or the driver's
 * {main} key) and registers it in the driver's suspensions table. */
void eventloop_suspension_create(zval *out, eventloop_driver *d, zend_object *key)
{
	eventloop_suspension *s;
	zval ptr;

	object_init_ex(out, eventloop_driver_suspension_ce);
	s = eventloop_suspension_from_obj(Z_OBJ_P(out));

	ZVAL_OBJ_COPY(&s->driver, &d->std);

	ZVAL_PTR(&ptr, Z_OBJ_P(out));
	if (zend_weakrefs_hash_add(&d->suspensions, key, &ptr)) {
		s->registered = true;
		s->fiber = eventloop_current_fiber();
	}
}

/* Removes an entry of the suspensions table: the key object was freed, the
 * suspension was freed, or the driver is clearing the table. */
void eventloop_suspension_registry_dtor(zval *zv)
{
	eventloop_suspension *s = eventloop_suspension_from_obj(Z_PTR_P(zv));

	s->registered = false;
	s->fiber = NULL;
}

/* The suspensions of a driver being freed stay usable for nothing but their
 * own free_obj, which then has nothing to unregister. */
void eventloop_suspension_registry_clear(eventloop_driver *d)
{
	uint32_t count = zend_hash_num_elements(&d->suspensions);

	if (count > 0) {
		zend_ulong *keys = safe_emalloc(count, sizeof(zend_ulong), 0);
		zend_ulong key;
		uint32_t i = 0;

		ZEND_HASH_FOREACH_NUM_KEY(&d->suspensions, key) {
			keys[i++] = key;
		} ZEND_HASH_FOREACH_END();

		for (i = 0; i < count; i++) {
			zend_weakrefs_hash_del(&d->suspensions, zend_weakref_key_to_object(keys[i]));
		}
		efree(keys);
	}

	zend_hash_destroy(&d->suspensions);
}

/* Objects created without the constructor (e.g. by unserialize()) have no driver. */
#define EVENTLOOP_SUSPENSION_CHECK(s) \
	if (UNEXPECTED(Z_TYPE((s)->driver) != IS_OBJECT)) { \
		zend_throw_error(NULL, "%s has not been created by a driver", ZSTR_VAL(eventloop_driver_suspension_ce->name)); \
		RETURN_THROWS(); \
	}

static void eventloop_suspension_throw_error(eventloop_suspension *s, const char *message)
{
	if (Z_TYPE(s->error) == IS_OBJECT) {
		zval error;
		ZVAL_COPY(&error, &s->error);
		zend_throw_exception_object(&error);
		return;
	}

	zend_throw_error(NULL, "%s", message);
}

ZEND_METHOD(Kinetis_EventLoop_Internal_DriverSuspension, resume)
{
	eventloop_suspension *s = eventloop_suspension_from_obj(Z_OBJ_P(ZEND_THIS));
	zval null_value, *value;
	eventloop_driver *d;

	/* resume(mixed $value = null): any value, and arguments past it are
	 * ignored, so there is nothing to check. */
	if (ZEND_NUM_ARGS() > 0) {
		value = ZEND_CALL_ARG(execute_data, 1);
	} else {
		ZVAL_NULL(&null_value);
		value = &null_value;
	}

	EVENTLOOP_SUSPENSION_CHECK(s);

	/* Ignore spurious resumes to old dead {main} suspension */
	if (s->dead_main) {
		return;
	}

	if (!s->pending) {
		eventloop_suspension_throw_error(s, "Must call suspend() before calling resume()");
		RETURN_THROWS();
	}

	s->pending = false;
	d = eventloop_driver_from_obj(Z_OBJ(s->driver));

	if (s->fiber) {
		eventloop_driver_queue_resume(d, s->fiber, value);
	} else {
		/* Suspend event loop fiber to {main}. */
		eventloop_driver_set_interrupt(d, false, value);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Internal_DriverSuspension, throw)
{
	eventloop_suspension *s = eventloop_suspension_from_obj(Z_OBJ_P(ZEND_THIS));
	zend_object *throwable;
	zval exception;
	eventloop_driver *d;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_OBJ_OF_CLASS(throwable, zend_ce_throwable)
	ZEND_PARSE_PARAMETERS_END();

	ZVAL_OBJ(&exception, throwable);

	EVENTLOOP_SUSPENSION_CHECK(s);

	/* Ignore spurious resumes to old dead {main} suspension */
	if (s->dead_main) {
		return;
	}

	if (!s->pending) {
		eventloop_suspension_throw_error(s, "Must call suspend() before calling throw()");
		RETURN_THROWS();
	}

	s->pending = false;
	d = eventloop_driver_from_obj(Z_OBJ(s->driver));

	if (s->fiber) {
		zval closure, args[2];

		eventloop_method_closure(&closure, eventloop_driver_suspension_ce, "throwintofiber", NULL);
		ZVAL_OBJ(&args[0], s->fiber);
		ZVAL_COPY_VALUE(&args[1], &exception);
		eventloop_driver_queue(d, &closure, 2, args);
		zval_ptr_dtor(&closure);
	} else {
		/* Suspend event loop fiber to {main}. */
		eventloop_driver_set_interrupt(d, true, &exception);
	}
}

static void eventloop_suspension_append_traces(eventloop_driver *d, smart_str *info)
{
	zend_class_entry *reflection_fiber_ce;
	zend_string *name = zend_string_init("ReflectionFiber", sizeof("ReflectionFiber") - 1, 0);
	zval fibers, *fiber_zv;
	zval *entry;

	reflection_fiber_ce = zend_lookup_class(name);
	zend_string_release(name);

	if (!reflection_fiber_ce) {
		return;
	}

	/* The fibers of the live suspensions, in registration order (as Revolt
	 * iterates its WeakMap), held while their traces are taken. */
	array_init(&fibers);
	ZEND_HASH_FOREACH_VAL(&d->suspensions, entry) {
		eventloop_suspension *s = eventloop_suspension_from_obj(Z_PTR_P(entry));

		if (s->fiber) {
			zval zv;

			ZVAL_OBJ_COPY(&zv, s->fiber);
			zend_hash_next_index_insert_new(Z_ARRVAL(fibers), &zv);
		}
	} ZEND_HASH_FOREACH_END();

	ZEND_HASH_FOREACH_VAL(Z_ARRVAL(fibers), fiber_zv) {
		zval reflection, trace, flags;

		if (EG(exception)) {
			break;
		}

		object_init_ex(&reflection, reflection_fiber_ce);
		zend_call_known_instance_method_with_1_params(reflection_fiber_ce->constructor,
			Z_OBJ(reflection), NULL, fiber_zv);

		ZVAL_LONG(&flags, DEBUG_BACKTRACE_IGNORE_ARGS);
		ZVAL_UNDEF(&trace);
		if (!EG(exception)) {
			eventloop_call_method(Z_OBJ(reflection), "gettrace", sizeof("gettrace") - 1, &trace, 1, &flags);
		}

		if (Z_TYPE(trace) == IS_ARRAY) {
			zend_string *formatted = eventloop_format_stacktrace(&trace, false);
			smart_str_appends(info, "\n\n");
			smart_str_append(info, formatted);
			zend_string_release(formatted);
		}

		zval_ptr_dtor(&trace);
		zval_ptr_dtor(&reflection);
	} ZEND_HASH_FOREACH_END();

	zval_ptr_dtor(&fibers);
}

ZEND_METHOD(Kinetis_EventLoop_Internal_DriverSuspension, suspend)
{
	eventloop_suspension *s = eventloop_suspension_from_obj(Z_OBJ_P(ZEND_THIS));
	zval result;
	bool is_throw;
	zend_object *fiber;
	eventloop_driver *d;

	EVENTLOOP_PARSE_PARAMETERS_NONE();

	EVENTLOOP_SUSPENSION_CHECK(s);

	/* Throw exception when trying to use old dead {main} suspension */
	if (s->dead_main) {
		zend_throw_error(NULL, "Suspension cannot be suspended after an uncaught exception is thrown from the event loop");
		RETURN_THROWS();
	}

	if (s->pending) {
		zend_throw_error(NULL, "Must call resume() or throw() before calling suspend() again");
		RETURN_THROWS();
	}

	fiber = s->fiber;
	if (fiber != eventloop_current_fiber()) {
		zend_throw_error(NULL, "Must not call suspend() from another fiber");
		RETURN_THROWS();
	}

	/* {main} cannot wait for a loop executing on its own stack (code the
	 * loop runs outside of callbacks, e.g. a destructor). Checked before the
	 * suspension changes: it stays usable once the loop returns. */
	if (!fiber && UNEXPECTED(eventloop_driver_from_obj(Z_OBJ(s->driver))->in_loop)) {
		zend_throw_error(NULL, "The event loop is already running");
		RETURN_THROWS();
	}

	s->pending = true;
	zval_ptr_dtor(&s->error);
	ZVAL_NULL(&s->error);

	/* Awaiting from within a fiber. */
	if (fiber) {
		zval old;

		ZVAL_COPY_VALUE(&old, &s->suspended_fiber);
		ZVAL_OBJ_COPY(&s->suspended_fiber, fiber);
		zval_ptr_dtor(&old);

		eventloop_fiber_suspend(NULL, return_value);

		if (EG(exception)) {
			if (instanceof_function(EG(exception)->ce, eventloop_fiber_error_ce)) {
				s->pending = false;
				zval_ptr_dtor(&s->suspended_fiber);
				ZVAL_NULL(&s->suspended_fiber);
				zval_ptr_dtor(&s->error);
				ZVAL_OBJ_COPY(&s->error, EG(exception));
			}
			RETURN_THROWS();
		}

		/* Setting suspendedFiber = null in finally would set the fiber to null if
		 * a fiber is destroyed as part of a cycle collection. */
		zval_ptr_dtor(&s->suspended_fiber);
		ZVAL_NULL(&s->suspended_fiber);
		return;
	}

	/* Awaiting from {main}. */
	d = eventloop_driver_from_obj(Z_OBJ(s->driver));

	/* Keep the driver alive while the loop runs. */
	GC_ADDREF(&d->std);

	if (!eventloop_driver_run_callback(d, &result, &is_throw)) {
		OBJ_RELEASE(&d->std);
		RETURN_THROWS();
	}

	if (s->pending) {
		smart_str info = {0};

		/* This is now a dead {main} suspension. */
		s->dead_main = true;

		/* Unset suspension for {main} using the {main} key. */
		zend_weakrefs_hash_del(&d->suspensions, Z_OBJ(d->main_key));

		/* Unwrap any uncaught exceptions from the event loop */
		if (Z_TYPE(result) != IS_UNDEF) {
			if (is_throw) {
				zend_throw_exception_object(&result);
			} else {
				zval_ptr_dtor(&result);
			}
			if (EG(exception)) {
				OBJ_RELEASE(&d->std);
				RETURN_THROWS();
			}
		}

		/* Collect any circular references before dumping pending suspensions. */
		zend_gc_collect_cycles();

		eventloop_suspension_append_traces(d, &info);
		smart_str_0(&info);

		OBJ_RELEASE(&d->std);

		if (!EG(exception)) {
			zend_throw_error(NULL,
				"Event loop terminated without resuming the current suspension (the cause is either a fiber deadlock, or an incorrectly unreferenced/canceled watcher):%s",
				info.s ? ZSTR_VAL(info.s) : "");
		}
		smart_str_free(&info);
		RETURN_THROWS();
	}

	OBJ_RELEASE(&d->std);

	if (Z_TYPE(result) == IS_UNDEF) {
		return;
	}

	if (is_throw) {
		zend_throw_exception_object(&result);
		RETURN_THROWS();
	}

	RETURN_COPY_VALUE(&result);
}

/* Queued by resume(): static function () use ($fiber, $value) */
ZEND_METHOD(Kinetis_EventLoop_Internal_DriverSuspension, resumeFiber)
{
	zval *fiber, *value, retval;

	ZEND_PARSE_PARAMETERS_START(2, -1)
		Z_PARAM_OBJECT_OF_CLASS(fiber, zend_ce_fiber)
		Z_PARAM_ZVAL(value)
	ZEND_PARSE_PARAMETERS_END();

	/* The fiber may be destroyed with suspension as part of the GC cycle collector.
	 * DriverSuspension::resume() queues the same as a typed microtask
	 * (eventloop_driver_queue_resume()); this method remains its description. */
	if (!eventloop_fiber_is_terminated(fiber)) {
		eventloop_fiber_resume(Z_OBJ_P(fiber), value, &retval);
		zval_ptr_dtor(&retval);
	}
}

/* Queued by throw(): static function () use ($fiber, $throwable) */
ZEND_METHOD(Kinetis_EventLoop_Internal_DriverSuspension, throwIntoFiber)
{
	zend_object *fiber, *throwable;
	zval exception, retval;

	ZEND_PARSE_PARAMETERS_START(2, -1)
		Z_PARAM_OBJ_OF_CLASS(fiber, zend_ce_fiber)
		Z_PARAM_OBJ_OF_CLASS(throwable, zend_ce_throwable)
	ZEND_PARSE_PARAMETERS_END();

	/* $fiber->throw($throwable), unless the fiber has been destroyed since. */
	if (((zend_fiber *)fiber)->context.status != ZEND_FIBER_STATUS_DEAD) {
		ZVAL_OBJ(&exception, throwable);
		ZVAL_UNDEF(&retval);
		zend_call_known_instance_method(eventloop_fiber_throw_fn, fiber, &retval, 1, &exception);
		zval_ptr_dtor(&retval);
	}
}

void eventloop_suspension_minit(void)
{
	eventloop_driver_suspension_ce->create_object = eventloop_suspension_create_object;
	eventloop_driver_suspension_ce->default_object_handlers = &eventloop_suspension_handlers;

	memcpy(&eventloop_suspension_handlers, zend_get_std_object_handlers(), sizeof(zend_object_handlers));
	eventloop_suspension_handlers.offset = offsetof(eventloop_suspension, std);
	eventloop_suspension_handlers.free_obj = eventloop_suspension_free_object;
	eventloop_suspension_handlers.get_gc = eventloop_suspension_get_gc;
	eventloop_suspension_handlers.get_constructor = eventloop_suspension_get_constructor;
	eventloop_suspension_handlers.clone_obj = NULL;
}
