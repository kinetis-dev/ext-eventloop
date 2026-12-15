/*
 * Copyright (c) 2026 Alon Noy
 *
 * Kinetis\EventLoop\Driver\TracingDriver: a port of revolt/event-loop's
 * debugging decorator recording creation and cancellation traces.
 */

#include "php_kinetis_eventloop.h"

#include "zend_smart_str.h"

typedef struct _eventloop_tracing {
	zval driver;
	HashTable enabled;         /* id => true */
	HashTable unreferenced;    /* id => true */
	HashTable creation_traces; /* id => string */
	HashTable cancel_traces;   /* id => string */
	zend_object std;
} eventloop_tracing;

static zend_object_handlers eventloop_tracing_handlers;

static zend_always_inline eventloop_tracing *eventloop_tracing_from_obj(zend_object *obj)
{
	return (eventloop_tracing *)((char *)obj - offsetof(eventloop_tracing, std));
}

#define EVENTLOOP_TRACING_FETCH(t) \
	eventloop_tracing *t = eventloop_tracing_from_obj(Z_OBJ_P(ZEND_THIS)); \
	if (UNEXPECTED(Z_TYPE(t->driver) != IS_OBJECT)) { \
		zend_throw_error(NULL, "Kinetis\\EventLoop\\Driver\\TracingDriver has not been constructed"); \
		RETURN_THROWS(); \
	}

static zend_object *eventloop_tracing_create_object(zend_class_entry *ce)
{
	eventloop_tracing *t = zend_object_alloc(sizeof(eventloop_tracing), ce);

	zend_object_std_init(&t->std, ce);
	object_properties_init(&t->std, ce);
	t->std.handlers = &eventloop_tracing_handlers;

	ZVAL_UNDEF(&t->driver);
	zend_hash_init(&t->enabled, 8, NULL, NULL, 0);
	zend_hash_init(&t->unreferenced, 8, NULL, NULL, 0);
	zend_hash_init(&t->creation_traces, 8, NULL, ZVAL_PTR_DTOR, 0);
	zend_hash_init(&t->cancel_traces, 8, NULL, ZVAL_PTR_DTOR, 0);

	return &t->std;
}

static void eventloop_tracing_free_object(zend_object *obj)
{
	eventloop_tracing *t = eventloop_tracing_from_obj(obj);

	zval_ptr_dtor(&t->driver);
	zend_hash_destroy(&t->enabled);
	zend_hash_destroy(&t->unreferenced);
	zend_hash_destroy(&t->creation_traces);
	zend_hash_destroy(&t->cancel_traces);

	zend_object_std_dtor(obj);
}

static HashTable *eventloop_tracing_get_gc(zend_object *obj, zval **table, int *n)
{
	eventloop_tracing *t = eventloop_tracing_from_obj(obj);
	zend_get_gc_buffer *buf = zend_get_gc_buffer_create();

	zend_get_gc_buffer_add_zval(buf, &t->driver);
	zend_get_gc_buffer_use(buf, table, n);

	return zend_std_get_properties(obj);
}

static void eventloop_tracing_set_true(HashTable *ht, zend_string *id)
{
	zval tmp;

	ZVAL_TRUE(&tmp);
	zend_hash_update(ht, id, &tmp);
}

static void eventloop_tracing_record(HashTable *ht, zend_string *id)
{
	zval trace;

	ZVAL_STR(&trace, eventloop_current_stacktrace());
	zend_hash_update(ht, id, &trace);
}

static bool eventloop_tracing_call(eventloop_tracing *t, const char *method, zval *retval, uint32_t argc, zval *argv)
{
	zval driver;

	ZVAL_COPY(&driver, &t->driver);
	eventloop_call_method(Z_OBJ(driver), method, strlen(method), retval, argc, argv);
	zval_ptr_dtor(&driver);

	return !EG(exception);
}

/* Forwards at most max_args arguments (extra arguments are ignored, as by userland methods). */
static void eventloop_tracing_forward(INTERNAL_FUNCTION_PARAMETERS, const char *method, uint32_t max_args)
{
	uint32_t argc = ZEND_NUM_ARGS();

	EVENTLOOP_TRACING_FETCH(t);
	eventloop_tracing_call(t, method, return_value, argc < max_args ? argc : max_args, ZEND_CALL_ARG(execute_data, 1));
}

static zend_string *eventloop_tracing_trace_or(HashTable *ht, zend_string *id, const char *fallback)
{
	zval *trace = zend_hash_find(ht, id);

	if (trace && Z_TYPE_P(trace) == IS_STRING) {
		return zend_string_copy(Z_STR_P(trace));
	}

	return zend_string_init(fallback, strlen(fallback), 0);
}

/* Adds creation and cancellation traces to a pending InvalidCallbackError. */
static void eventloop_tracing_add_info(eventloop_tracing *t, zend_string *id)
{
	zend_object *error;
	zval error_zv, args[2], retval;

	if (!EG(exception) || !instanceof_function(EG(exception)->ce, eventloop_invalid_callback_error_ce)) {
		return;
	}

	error = eventloop_take_exception();
	ZVAL_OBJ(&error_zv, error);

	ZVAL_STRING(&args[0], "Creation trace");
	ZVAL_STR(&args[1], eventloop_tracing_trace_or(&t->creation_traces, id, "No creation trace, yet."));
	ZVAL_UNDEF(&retval);
	eventloop_call_method(error, "addInfo", sizeof("addInfo") - 1, &retval, 2, args);
	zval_ptr_dtor(&retval);
	zval_ptr_dtor(&args[0]);
	zval_ptr_dtor(&args[1]);

	ZVAL_STRING(&args[0], "Cancellation trace");
	ZVAL_STR(&args[1], eventloop_tracing_trace_or(&t->cancel_traces, id, "No cancellation trace, yet."));
	ZVAL_UNDEF(&retval);
	eventloop_call_method(error, "addInfo", sizeof("addInfo") - 1, &retval, 2, args);
	zval_ptr_dtor(&retval);
	zval_ptr_dtor(&args[0]);
	zval_ptr_dtor(&args[1]);

	if (EG(exception)) {
		zval_ptr_dtor(&error_zv);
		return;
	}

	zend_throw_exception_object(&error_zv);
}

static void eventloop_tracing_cancel(eventloop_tracing *t, zend_string *id)
{
	zval arg, retval;

	ZVAL_STR(&arg, id);
	ZVAL_UNDEF(&retval);
	if (!eventloop_tracing_call(t, "cancel", &retval, 1, &arg)) {
		zval_ptr_dtor(&retval);
		return;
	}
	zval_ptr_dtor(&retval);

	if (!zend_hash_exists(&t->cancel_traces, id)) {
		eventloop_tracing_record(&t->cancel_traces, id);
	}

	zend_hash_del(&t->enabled, id);
	zend_hash_del(&t->unreferenced, id);
}

void eventloop_tracing_cancel_callback(zend_object *tracing, zend_string *id)
{
	eventloop_tracing *t;

	if (UNEXPECTED(tracing->ce != eventloop_tracing_driver_ce)) {
		zend_throw_error(NULL, "Kinetis\\EventLoop\\Driver\\TracingDriver expected, %s given", ZSTR_VAL(tracing->ce->name));
		return;
	}

	t = eventloop_tracing_from_obj(tracing);
	if (Z_TYPE(t->driver) != IS_OBJECT) {
		zend_throw_error(NULL, "Kinetis\\EventLoop\\Driver\\TracingDriver has not been constructed");
		return;
	}

	eventloop_tracing_cancel(t, id);
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, __construct)
{
	eventloop_tracing *t = eventloop_tracing_from_obj(Z_OBJ_P(ZEND_THIS));
	zval *driver;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_OBJECT_OF_CLASS(driver, eventloop_driver_ce)
	ZEND_PARSE_PARAMETERS_END();

	if (Z_TYPE(t->driver) != IS_UNDEF) {
		zend_throw_error(NULL, "Cannot modify readonly property Kinetis\\EventLoop\\Driver\\TracingDriver::$driver");
		RETURN_THROWS();
	}

	ZVAL_COPY(&t->driver, driver);
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, run)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	eventloop_tracing_forward(INTERNAL_FUNCTION_PARAM_PASSTHRU, "run", 0);
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, stop)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	eventloop_tracing_forward(INTERNAL_FUNCTION_PARAM_PASSTHRU, "stop", 0);
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, getSuspension)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	eventloop_tracing_forward(INTERNAL_FUNCTION_PARAM_PASSTHRU, "getSuspension", 0);
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, isRunning)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	eventloop_tracing_forward(INTERNAL_FUNCTION_PARAM_PASSTHRU, "isRunning", 0);
}

static void eventloop_tracing_register(INTERNAL_FUNCTION_PARAMETERS, const char *method, uint32_t argc, zval *args, bool wrap)
{
	EVENTLOOP_TRACING_FETCH(t);
	zval call_args[2];
	uint32_t i;

	for (i = 0; i < argc; i++) {
		ZVAL_COPY_VALUE(&call_args[i], &args[i]);
	}

	if (wrap) {
		/* function (...$args) use ($closure) { $this->cancel($args[0]); return $closure(...$args); }:
		 * CallbackFiber::invokeWrapped() bound to a context owning $this and $closure. */
		eventloop_context_closure(&call_args[argc - 1], EVENTLOOP_CONTEXT_TRACING_WRAPPER, &t->std, &args[argc - 1], NULL);
	}

	eventloop_tracing_call(t, method, return_value, argc, call_args);

	if (wrap) {
		zval_ptr_dtor(&call_args[argc - 1]);
	}

	if (EG(exception) || Z_TYPE_P(return_value) != IS_STRING) {
		return;
	}

	eventloop_tracing_record(&t->creation_traces, Z_STR_P(return_value));
	eventloop_tracing_set_true(&t->enabled, Z_STR_P(return_value));
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, defer)
{
	EVENTLOOP_CB_ARGS(cb, EVENTLOOP_CB_DEFER);

	eventloop_tracing_register(INTERNAL_FUNCTION_PARAM_PASSTHRU, "defer", 1, cb.closure, true);
}

/* delay() wraps the closure to cancel it once called, as defer() does;
 * repeat() does not. */
static void eventloop_tracing_timer(INTERNAL_FUNCTION_PARAMETERS, bool repeat)
{
	zval args[2];
	EVENTLOOP_CB_ARGS(cb, repeat ? EVENTLOOP_CB_REPEAT : EVENTLOOP_CB_DELAY);

	ZVAL_DOUBLE(&args[0], cb.subject.seconds);
	ZVAL_COPY_VALUE(&args[1], cb.closure);
	eventloop_tracing_register(INTERNAL_FUNCTION_PARAM_PASSTHRU, repeat ? "repeat" : "delay", 2, args, !repeat);
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, delay)
{
	eventloop_tracing_timer(INTERNAL_FUNCTION_PARAM_PASSTHRU, false);
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, repeat)
{
	eventloop_tracing_timer(INTERNAL_FUNCTION_PARAM_PASSTHRU, true);
}

static void eventloop_tracing_stream(INTERNAL_FUNCTION_PARAMETERS, eventloop_cb_type type)
{
	zval args[2];
	EVENTLOOP_CB_ARGS(cb, type);

	ZVAL_COPY_VALUE(&args[0], cb.subject.stream);
	ZVAL_COPY_VALUE(&args[1], cb.closure);
	eventloop_tracing_register(INTERNAL_FUNCTION_PARAM_PASSTHRU, type == EVENTLOOP_CB_READABLE ? "onReadable" : "onWritable", 2, args, false);
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, onReadable)
{
	eventloop_tracing_stream(INTERNAL_FUNCTION_PARAM_PASSTHRU, EVENTLOOP_CB_READABLE);
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, onWritable)
{
	eventloop_tracing_stream(INTERNAL_FUNCTION_PARAM_PASSTHRU, EVENTLOOP_CB_WRITABLE);
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, onSignal)
{
	zval args[2];
	EVENTLOOP_CB_ARGS(cb, EVENTLOOP_CB_SIGNAL);

	ZVAL_LONG(&args[0], cb.subject.signal);
	ZVAL_COPY_VALUE(&args[1], cb.closure);
	eventloop_tracing_register(INTERNAL_FUNCTION_PARAM_PASSTHRU, "onSignal", 2, args, false);
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, enable)
{
	zend_string *id;
	zval arg, retval;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_STR(id)
	ZEND_PARSE_PARAMETERS_END();

	{
		EVENTLOOP_TRACING_FETCH(t);

		ZVAL_STR(&arg, id);
		ZVAL_UNDEF(&retval);
		if (eventloop_tracing_call(t, "enable", &retval, 1, &arg)) {
			eventloop_tracing_set_true(&t->enabled, id);
		} else {
			eventloop_tracing_add_info(t, id);
		}
		zval_ptr_dtor(&retval);

		if (EG(exception)) {
			RETURN_THROWS();
		}

		RETURN_STR_COPY(id);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, cancel)
{
	zend_string *id;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_STR(id)
	ZEND_PARSE_PARAMETERS_END();

	{
		EVENTLOOP_TRACING_FETCH(t);
		eventloop_tracing_cancel(t, id);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, disable)
{
	zend_string *id;
	zval arg, retval;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_STR(id)
	ZEND_PARSE_PARAMETERS_END();

	{
		EVENTLOOP_TRACING_FETCH(t);

		ZVAL_STR(&arg, id);
		ZVAL_UNDEF(&retval);
		if (!eventloop_tracing_call(t, "disable", &retval, 1, &arg)) {
			zval_ptr_dtor(&retval);
			RETURN_THROWS();
		}
		zval_ptr_dtor(&retval);

		zend_hash_del(&t->enabled, id);
		RETURN_STR_COPY(id);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, reference)
{
	zend_string *id;
	zval arg, retval;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_STR(id)
	ZEND_PARSE_PARAMETERS_END();

	{
		EVENTLOOP_TRACING_FETCH(t);

		ZVAL_STR(&arg, id);
		ZVAL_UNDEF(&retval);
		if (eventloop_tracing_call(t, "reference", &retval, 1, &arg)) {
			zend_hash_del(&t->unreferenced, id);
		} else {
			eventloop_tracing_add_info(t, id);
		}
		zval_ptr_dtor(&retval);

		if (EG(exception)) {
			RETURN_THROWS();
		}

		RETURN_STR_COPY(id);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, unreference)
{
	zend_string *id;
	zval arg, retval;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_STR(id)
	ZEND_PARSE_PARAMETERS_END();

	{
		EVENTLOOP_TRACING_FETCH(t);

		ZVAL_STR(&arg, id);
		ZVAL_UNDEF(&retval);
		if (!eventloop_tracing_call(t, "unreference", &retval, 1, &arg)) {
			zval_ptr_dtor(&retval);
			RETURN_THROWS();
		}
		zval_ptr_dtor(&retval);

		eventloop_tracing_set_true(&t->unreferenced, id);
		RETURN_STR_COPY(id);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, setErrorHandler)
{
	zval *handler;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_OBJECT_OF_CLASS_OR_NULL(handler, zend_ce_closure)
	ZEND_PARSE_PARAMETERS_END();

	(void)handler;
	eventloop_tracing_forward(INTERNAL_FUNCTION_PARAM_PASSTHRU, "setErrorHandler", 1);
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, getErrorHandler)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	eventloop_tracing_forward(INTERNAL_FUNCTION_PARAM_PASSTHRU, "getErrorHandler", 0);
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, getHandle)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	eventloop_tracing_forward(INTERNAL_FUNCTION_PARAM_PASSTHRU, "getHandle", 0);
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, dump)
{
	zend_string *id;
	smart_str dump = {0};
	size_t len;

	EVENTLOOP_PARSE_PARAMETERS_NONE();

	{
		EVENTLOOP_TRACING_FETCH(t);

		smart_str_appends(&dump, "Enabled, referenced callbacks keeping the loop running: ");

		ZEND_HASH_FOREACH_STR_KEY(&t->enabled, id) {
			zend_string *trace;

			if (!id || zend_hash_exists(&t->unreferenced, id)) {
				continue;
			}

			smart_str_appends(&dump, "Callback identifier: ");
			smart_str_append(&dump, id);
			smart_str_appends(&dump, "\r\n");
			trace = eventloop_tracing_trace_or(&t->creation_traces, id, "No creation trace, yet.");
			smart_str_append(&dump, trace);
			zend_string_release(trace);
			smart_str_appends(&dump, "\r\n\r\n");
		} ZEND_HASH_FOREACH_END();

		smart_str_0(&dump);

		/* rtrim() */
		len = ZSTR_LEN(dump.s);
		while (len > 0) {
			char c = ZSTR_VAL(dump.s)[len - 1];
			if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != '\0' && c != '\x0B') {
				break;
			}
			len--;
		}

		RETVAL_STRINGL(ZSTR_VAL(dump.s), len);
		smart_str_free(&dump);
	}
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, getIdentifiers)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	eventloop_tracing_forward(INTERNAL_FUNCTION_PARAM_PASSTHRU, "getIdentifiers", 0);
}

static void eventloop_tracing_id_forward(INTERNAL_FUNCTION_PARAMETERS, const char *method)
{
	zend_string *id;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_STR(id)
	ZEND_PARSE_PARAMETERS_END();

	(void)id;
	eventloop_tracing_forward(INTERNAL_FUNCTION_PARAM_PASSTHRU, method, 1);
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, getType)
{
	eventloop_tracing_id_forward(INTERNAL_FUNCTION_PARAM_PASSTHRU, "getType");
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, isEnabled)
{
	eventloop_tracing_id_forward(INTERNAL_FUNCTION_PARAM_PASSTHRU, "isEnabled");
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, isReferenced)
{
	eventloop_tracing_id_forward(INTERNAL_FUNCTION_PARAM_PASSTHRU, "isReferenced");
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, __debugInfo)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	eventloop_tracing_forward(INTERNAL_FUNCTION_PARAM_PASSTHRU, "__debugInfo", 0);
}

ZEND_METHOD(Kinetis_EventLoop_Driver_TracingDriver, queue)
{
	zval *closure, *args;
	uint32_t argc;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_OBJECT_OF_CLASS(closure, zend_ce_closure)
		Z_PARAM_VARIADIC('*', args, argc)
	ZEND_PARSE_PARAMETERS_END();

	(void)closure;
	(void)args;
	(void)argc;
	eventloop_tracing_forward(INTERNAL_FUNCTION_PARAM_PASSTHRU, "queue", UINT32_MAX);
}

void eventloop_tracing_minit(void)
{
	eventloop_tracing_driver_ce->create_object = eventloop_tracing_create_object;
	eventloop_tracing_driver_ce->default_object_handlers = &eventloop_tracing_handlers;

	memcpy(&eventloop_tracing_handlers, zend_get_std_object_handlers(), sizeof(zend_object_handlers));
	eventloop_tracing_handlers.offset = offsetof(eventloop_tracing, std);
	eventloop_tracing_handlers.free_obj = eventloop_tracing_free_object;
	eventloop_tracing_handlers.get_gc = eventloop_tracing_get_gc;
	eventloop_tracing_handlers.clone_obj = NULL;
}
