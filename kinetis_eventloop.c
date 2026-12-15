/*
 * Copyright (c) 2026 Alon Noy
 *
 * Module entry, the Kinetis\EventLoop facade, the exception classes,
 * FiberLocal, DriverFactory and shared helpers.
 */

#include "php_kinetis_eventloop.h"

#include "ext/standard/info.h"
#include "zend_builtin_functions.h"
#include "zend_enum.h"
#include "zend_smart_str.h"
#include "zend_weakrefs.h"

#include "kinetis_eventloop_arginfo.h"

ZEND_BEGIN_MODULE_GLOBALS(kinetis_eventloop)
	zval callback_type_cases[6];
ZEND_END_MODULE_GLOBALS(kinetis_eventloop)

ZEND_DECLARE_MODULE_GLOBALS(kinetis_eventloop)
#define EVENTLOOP_G(v) ZEND_MODULE_GLOBALS_ACCESSOR(kinetis_eventloop, v)

zend_class_entry *eventloop_event_loop_ce;
zend_class_entry *eventloop_driver_ce;
zend_class_entry *eventloop_suspension_ce;
zend_class_entry *eventloop_callback_type_ce;
zend_class_entry *eventloop_invalid_callback_error_ce;
zend_class_entry *eventloop_uncaught_throwable_ce;
zend_class_entry *eventloop_unsupported_feature_ce;
zend_class_entry *eventloop_fiber_local_ce;
zend_class_entry *eventloop_driver_factory_ce;
zend_class_entry *eventloop_abstract_driver_ce;
zend_class_entry *eventloop_driver_suspension_ce;
zend_class_entry *eventloop_callback_fiber_ce;
zend_class_entry *eventloop_native_driver_ce;
zend_class_entry *eventloop_stream_select_driver_ce;
zend_class_entry *eventloop_ev_driver_ce;
zend_class_entry *eventloop_event_driver_ce;
zend_class_entry *eventloop_uv_driver_ce;
zend_class_entry *eventloop_io_poll_driver_ce;
zend_class_entry *eventloop_tracing_driver_ce;
zend_class_entry *eventloop_weakmap_ce;
zend_class_entry *eventloop_fiber_error_ce;

zend_function *eventloop_fiber_throw_fn;

static zend_property_info *eventloop_event_loop_driver_prop;
static zend_property_info *eventloop_fiber_local_main_prop;
static zend_property_info *eventloop_fiber_local_storage_prop;

/* {{{ Generic helpers */
bool eventloop_fiber_create(zval *out, zval *callable)
{
	object_init_ex(out, zend_ce_fiber);
	zend_call_known_instance_method_with_1_params(zend_ce_fiber->constructor, Z_OBJ_P(out), NULL, callable);

	if (UNEXPECTED(EG(exception))) {
		zval_ptr_dtor(out);
		ZVAL_UNDEF(out);
		return false;
	}

	return true;
}

/* Fiber::start(), Fiber::suspend() and Fiber::resume() without their call
 * frames: the same checks and FiberError messages as the methods (Zend/
 * zend_fibers.c), then the engine's switch. Like the methods, the switch
 * links the fiber's frames to EG(current_execute_data), here the internal
 * frame of the extension method making the call. */
static zend_always_inline bool eventloop_fiber_switch_allowed(void)
{
	/* zend_call_function() calls nothing while an exception is pending, so
	 * the methods never switched then: the exception stays the caller's. */
	if (UNEXPECTED(EG(exception))) {
		return false;
	}

	if (UNEXPECTED(zend_fiber_switch_blocked())) {
		zend_throw_error(eventloop_fiber_error_ce, "Cannot switch fibers in current execution context");
		return false;
	}

	return true;
}

bool eventloop_fiber_start(zend_object *obj, uint32_t argc, zval *argv, zval *retval)
{
	zend_fiber *fiber = (zend_fiber *)obj;
	zend_result result;

	ZEND_ASSERT(obj->ce == zend_ce_fiber);
	ZVAL_UNDEF(retval);

	if (!eventloop_fiber_switch_allowed()) {
		return false;
	}

	if (fiber->context.status != ZEND_FIBER_STATUS_INIT) {
		zend_throw_error(eventloop_fiber_error_ce, "Cannot start a fiber that has already been started");
		return false;
	}

	/* What Fiber::start()'s variadic parameter sets; the arguments are
	 * copied into the fiber's first frame before the switch returns. */
	fiber->fci.params = argv;
	fiber->fci.param_count = argc;
	fiber->fci.named_params = NULL;

	result = zend_fiber_start(fiber, retval);

	fiber->fci.params = NULL;
	fiber->fci.param_count = 0;

	return result == SUCCESS;
}

void eventloop_fiber_suspend(zval *value, zval *retval)
{
	zend_fiber *fiber = EG(active_fiber);

	ZVAL_UNDEF(retval);

	if (UNEXPECTED(EG(exception))) {
		return;
	}

	if (UNEXPECTED(!fiber)) {
		zend_throw_error(eventloop_fiber_error_ce, "Cannot suspend outside of a fiber");
		return;
	}

	if (UNEXPECTED(fiber->flags & ZEND_FIBER_FLAG_DESTROYED)) {
		zend_throw_error(eventloop_fiber_error_ce, "Cannot suspend in a force-closed fiber");
		return;
	}

	if (!eventloop_fiber_switch_allowed()) {
		return;
	}

	ZEND_ASSERT(fiber->context.status == ZEND_FIBER_STATUS_RUNNING || fiber->context.status == ZEND_FIBER_STATUS_SUSPENDED);

	zend_fiber_suspend(fiber, value, retval);
}

void eventloop_fiber_resume(zend_object *obj, zval *value, zval *retval)
{
	zend_fiber *fiber = (zend_fiber *)obj;

	ZEND_ASSERT(obj->ce == zend_ce_fiber);
	ZVAL_UNDEF(retval);

	if (!eventloop_fiber_switch_allowed()) {
		return;
	}

	if (UNEXPECTED(fiber->context.status != ZEND_FIBER_STATUS_SUSPENDED || fiber->caller != NULL)) {
		zend_throw_error(eventloop_fiber_error_ce, "Cannot resume a fiber that is not suspended");
		return;
	}

	zend_fiber_resume(fiber, value, retval);
}

void eventloop_method_closure(zval *out, zend_class_entry *ce, const char *name, zend_object *this_obj)
{
	zend_function *fn = zend_hash_str_find_ptr(&ce->function_table, name, strlen(name));

	ZEND_ASSERT(fn != NULL);

#if PHP_VERSION_ID >= 80600
	/* PHP 8.6 takes the bound object itself instead of a zval. */
	zend_create_fake_closure(out, fn, ce, this_obj ? this_obj->ce : ce, this_obj);
#else
	if (this_obj) {
		zval this_zv;

		ZVAL_OBJ(&this_zv, this_obj);
		zend_create_fake_closure(out, fn, ce, this_obj->ce, &this_zv);
	} else {
		zend_create_fake_closure(out, fn, ce, ce, NULL);
	}
#endif
}

bool eventloop_call_function(const char *name, size_t name_len, zval *retval, uint32_t argc, zval *argv)
{
	zval fname;
	zend_result result;

	ZVAL_STRINGL(&fname, name, name_len);
	result = call_user_function(NULL, NULL, &fname, retval, argc, argv);
	zval_ptr_dtor(&fname);

	return result == SUCCESS;
}

bool eventloop_call_method(zend_object *obj, const char *name, size_t name_len, zval *retval, uint32_t argc, zval *argv)
{
	zval fname, object;
	zend_result result;

	ZVAL_OBJ(&object, obj);
	ZVAL_STRINGL(&fname, name, name_len);
	result = call_user_function(NULL, &object, &fname, retval, argc, argv);
	zval_ptr_dtor(&fname);

	return result == SUCCESS;
}

bool eventloop_call_closure(zval *closure, zval *retval, uint32_t argc, zval *argv)
{
	zend_class_entry *ce;
	zend_function *fn;
	zend_object *this_obj;
	zend_object *obj = Z_OBJ_P(closure);

	if (UNEXPECTED(obj->handlers->get_closure(obj, &ce, &fn, &this_obj, 0) != SUCCESS)) {
		zend_throw_error(NULL, "Object of type %s is not callable", ZSTR_VAL(obj->ce->name));
		return false;
	}

	zend_call_known_function(fn, this_obj, ce, retval, argc, argv, NULL);
	return true;
}

#if PHP_VERSION_ID >= 80600
/* The object eventloop_call_closure() makes zend_call_function() pin: from PHP
 * 8.6 on, zend_call_function() holds a reference to $this of a non-static
 * callee until the call returns (pinned_this, Zend/zend_execute_API.c). */
zend_object *eventloop_closure_pinned_this(zval *closure)
{
	zend_class_entry *ce;
	zend_function *fn;
	zend_object *this_obj;
	zend_object *obj = Z_OBJ_P(closure);

	if (UNEXPECTED(obj->handlers->get_closure(obj, &ce, &fn, &this_obj, 0) != SUCCESS)) {
		return NULL;
	}

	return (fn->common.fn_flags & ZEND_ACC_STATIC) ? NULL : this_obj;
}
#endif

bool eventloop_closure_can_consume_args(zval *closure, uint32_t argc, zval *argv)
{
	zend_class_entry *ce;
	zend_function *fn;
	zend_object *this_obj;
	zend_object *obj = Z_OBJ_P(closure);
	uint32_t i;

	if (UNEXPECTED(obj->handlers->get_closure(obj, &ce, &fn, &this_obj, 0) != SUCCESS)) {
		return false;
	}

	/* zend_call_function() copies every argument into the frame of a user
	 * function, unless the function is deprecated (the deprecation notice may
	 * throw before the copy) or takes the argument by reference. */
	if (fn->type != ZEND_USER_FUNCTION || (fn->common.fn_flags & ZEND_ACC_DEPRECATED) || EG(exception)) {
		return false;
	}

	for (i = 0; i < argc; i++) {
		if (ARG_SHOULD_BE_SENT_BY_REF(fn, i + 1) || Z_ISREF(argv[i])) {
			return false;
		}
	}

	return true;
}

void eventloop_call_closure_consuming(zval *closure, zval *retval, uint32_t argc, zval *argv)
{
	uint32_t i;

	/* Hand our references over to the frame, as `$closure(...$args, ...($args = []))`
	 * does, so an argument is released as soon as the callee drops it. */
	for (i = 0; i < argc; i++) {
		if (Z_REFCOUNTED(argv[i])) {
			GC_DELREF(Z_COUNTED(argv[i]));
		}
	}

	eventloop_call_closure(closure, retval, argc, argv);
}

zend_object *eventloop_take_exception(void)
{
	zend_object *exception = EG(exception);

	GC_ADDREF(exception);
	zend_clear_exception();

	return exception;
}

/* ClosureHelper::getDescription() */
zend_string *eventloop_closure_description(zval *closure)
{
	const zend_function *fn;
	smart_str str = {0};

	if (Z_TYPE_P(closure) != IS_OBJECT || Z_OBJCE_P(closure) != zend_ce_closure) {
		return zend_string_init("???", 3, 0);
	}

	fn = zend_get_closure_method_def(Z_OBJ_P(closure));

	if (fn->common.scope) {
		smart_str_append(&str, fn->common.scope->name);
		smart_str_appends(&str, "::");
	}
	smart_str_append(&str, fn->common.function_name);

	if (fn->type == ZEND_USER_FUNCTION && fn->op_array.filename && fn->op_array.line_start) {
		smart_str_appends(&str, " defined in ");
		smart_str_append(&str, fn->op_array.filename);
		smart_str_appendc(&str, ':');
		smart_str_append_long(&str, (zend_long)fn->op_array.line_start);
	}

	smart_str_0(&str);
	return str.s;
}

zend_string *eventloop_format_stacktrace(zval *trace, bool require_line)
{
	smart_str str = {0};
	zend_ulong index;
	zval *frame;
	bool first = true;

	ZEND_HASH_FOREACH_NUM_KEY_VAL(Z_ARRVAL_P(trace), index, frame) {
		zval *file, *line, *class_name, *type, *function;

		if (Z_TYPE_P(frame) != IS_ARRAY) {
			continue;
		}

		if (!first) {
			smart_str_appendc(&str, '\n');
		}
		first = false;

		smart_str_appendc(&str, '#');
		smart_str_append_unsigned(&str, index);
		smart_str_appendc(&str, ' ');

		file = zend_hash_str_find(Z_ARRVAL_P(frame), "file", sizeof("file") - 1);
		line = zend_hash_str_find(Z_ARRVAL_P(frame), "line", sizeof("line") - 1);
		if (file && Z_TYPE_P(file) != IS_NULL && (!require_line || (line && Z_TYPE_P(line) != IS_NULL))) {
			zend_string *s = zval_get_string(file);
			smart_str_append(&str, s);
			zend_string_release(s);
			smart_str_appendc(&str, ':');
			if (line) {
				s = zval_get_string(line);
				smart_str_append(&str, s);
				zend_string_release(s);
			}
			smart_str_appendc(&str, ' ');
		}

		class_name = zend_hash_str_find(Z_ARRVAL_P(frame), "class", sizeof("class") - 1);
		type = zend_hash_str_find(Z_ARRVAL_P(frame), "type", sizeof("type") - 1);
		if (class_name && type && Z_TYPE_P(class_name) == IS_STRING && Z_TYPE_P(type) == IS_STRING) {
			smart_str_append(&str, Z_STR_P(class_name));
			smart_str_append(&str, Z_STR_P(type));
		}

		function = zend_hash_str_find(Z_ARRVAL_P(frame), "function", sizeof("function") - 1);
		if (function && Z_TYPE_P(function) == IS_STRING) {
			smart_str_append(&str, Z_STR_P(function));
		}
		smart_str_appends(&str, "()");
	} ZEND_HASH_FOREACH_END();

	if (!str.s) {
		return ZSTR_EMPTY_ALLOC();
	}

	smart_str_0(&str);
	return str.s;
}

zend_string *eventloop_current_stacktrace(void)
{
	zval trace;
	zend_string *result;

	zend_fetch_debug_backtrace(&trace, 0, DEBUG_BACKTRACE_IGNORE_ARGS, 0);
	result = eventloop_format_stacktrace(&trace, true);
	zval_ptr_dtor(&trace);

	return result;
}

zval *eventloop_weakmap_get(zval *map, zend_object *key, zval *rv)
{
	zval key_zv;

	ZVAL_OBJ(&key_zv, key);
	ZVAL_UNDEF(rv);

	if (!Z_OBJ_HT_P(map)->has_dimension(Z_OBJ_P(map), &key_zv, 0)) {
		return NULL;
	}

	return Z_OBJ_HT_P(map)->read_dimension(Z_OBJ_P(map), &key_zv, BP_VAR_IS, rv);
}

void eventloop_weakmap_set(zval *map, zend_object *key, zval *value)
{
	zval key_zv;

	ZVAL_OBJ(&key_zv, key);
	Z_OBJ_HT_P(map)->write_dimension(Z_OBJ_P(map), &key_zv, value);
}

void eventloop_weakmap_unset(zval *map, zend_object *key)
{
	zval key_zv;

	ZVAL_OBJ(&key_zv, key);
	Z_OBJ_HT_P(map)->unset_dimension(Z_OBJ_P(map), &key_zv);
}

/* Direct access to a declared static property of a final internal class. */
static zval *eventloop_static_slot(zend_class_entry *ce, zend_property_info *info)
{
	zval *slot;

	if (UNEXPECTED(!CE_STATIC_MEMBERS(ce))) {
		zend_class_init_statics(ce);
	}

	slot = CE_STATIC_MEMBERS(ce) + info->offset;
	ZVAL_DEINDIRECT(slot);
	ZVAL_DEREF(slot);

	return slot;
}

static void eventloop_static_assign(zval *slot, zval *value)
{
	zval old;

	ZVAL_COPY_VALUE(&old, slot);
	ZVAL_COPY(slot, value);
	zval_ptr_dtor(&old);
}

zval *eventloop_callback_type_case(eventloop_cb_type type)
{
	static const char *names[] = {"Defer", "Delay", "Repeat", "Readable", "Writable", "Signal"};
	zval *zv = &EVENTLOOP_G(callback_type_cases)[type];

	if (UNEXPECTED(Z_TYPE_P(zv) != IS_OBJECT)) {
		ZVAL_OBJ(zv, zend_enum_get_case_cstr(eventloop_callback_type_ce, names[type]));
	}

	return zv;
}
/* }}} */

/* {{{ Kinetis\EventLoop\InvalidCallbackError */
static void eventloop_invalid_callback_error_init(zend_object *obj, zend_string *id, zend_long code, zend_string *message)
{
	zval args[2];

	ZVAL_STR(&args[0], message);
	ZVAL_LONG(&args[1], code);
	zend_call_known_instance_method(zend_ce_error->constructor, obj, NULL, 2, args);

	zend_update_property_str(eventloop_invalid_callback_error_ce, obj, "callbackId", sizeof("callbackId") - 1, id);
	zend_update_property_str(eventloop_invalid_callback_error_ce, obj, "rawMessage", sizeof("rawMessage") - 1, message);
}

static void eventloop_invalid_callback_error_create(zval *out, zend_string *id, zend_long code, zend_string *message)
{
	object_init_ex(out, eventloop_invalid_callback_error_ce);
	eventloop_invalid_callback_error_init(Z_OBJ_P(out), id, code, message);
}

void eventloop_throw_invalid_identifier(zend_string *id)
{
	zval error;
	zend_string *message = zend_strpprintf(0, "Invalid callback identifier %s", ZSTR_VAL(id));

	eventloop_invalid_callback_error_create(&error, id, 2, message);
	zend_string_release(message);
	zend_throw_exception_object(&error);
}

void eventloop_invalid_callback_error_non_null_return(zval *out, zend_string *id, zval *closure)
{
	zend_string *description = eventloop_closure_description(closure);
	zend_string *message = zend_strpprintf(0, "Non-null return value received from callback %s", ZSTR_VAL(description));

	eventloop_invalid_callback_error_create(out, id, 1, message);
	zend_string_release(message);
	zend_string_release(description);
}

ZEND_METHOD(Kinetis_EventLoop_InvalidCallbackError, nonNullReturn)
{
	zend_string *id;
	zend_object *callback;
	zval closure;

	ZEND_PARSE_PARAMETERS_START(2, -1)
		Z_PARAM_STR(id)
		Z_PARAM_OBJ_OF_CLASS(callback, zend_ce_closure)
	ZEND_PARSE_PARAMETERS_END();

	ZVAL_OBJ(&closure, callback);
	eventloop_invalid_callback_error_non_null_return(return_value, id, &closure);
}

ZEND_METHOD(Kinetis_EventLoop_InvalidCallbackError, invalidIdentifier)
{
	zend_string *id, *message;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_STR(id)
	ZEND_PARSE_PARAMETERS_END();

	message = zend_strpprintf(0, "Invalid callback identifier %s", ZSTR_VAL(id));
	eventloop_invalid_callback_error_create(return_value, id, 2, message);
	zend_string_release(message);
}

ZEND_METHOD(Kinetis_EventLoop_InvalidCallbackError, __construct)
{
	zend_string *id, *message;
	zend_long code;

	ZEND_PARSE_PARAMETERS_START(3, -1)
		Z_PARAM_STR(id)
		Z_PARAM_LONG(code)
		Z_PARAM_STR(message)
	ZEND_PARSE_PARAMETERS_END();

	eventloop_invalid_callback_error_init(Z_OBJ_P(ZEND_THIS), id, code, message);
}

ZEND_METHOD(Kinetis_EventLoop_InvalidCallbackError, getCallbackId)
{
	zval rv, *id;

	EVENTLOOP_PARSE_PARAMETERS_NONE();

	id = zend_read_property(eventloop_invalid_callback_error_ce, Z_OBJ_P(ZEND_THIS),
		"callbackId", sizeof("callbackId") - 1, 0, &rv);
	RETURN_COPY_DEREF(id);
}

ZEND_METHOD(Kinetis_EventLoop_InvalidCallbackError, addInfo)
{
	zend_string *key, *message, *info_key;
	zval rv, *info, *raw, *info_message, copy;
	smart_str str = {0};

	ZEND_PARSE_PARAMETERS_START(2, -1)
		Z_PARAM_STR(key)
		Z_PARAM_STR(message)
	ZEND_PARSE_PARAMETERS_END();

	info = zend_read_property(eventloop_invalid_callback_error_ce, Z_OBJ_P(ZEND_THIS), "info", sizeof("info") - 1, 0, &rv);
	ZVAL_DEREF(info);
	if (Z_TYPE_P(info) == IS_ARRAY) {
		ZVAL_ARR(&copy, zend_array_dup(Z_ARRVAL_P(info)));
	} else {
		array_init(&copy);
	}

	{
		zval value;
		ZVAL_STR_COPY(&value, message);
		zend_symtable_update(Z_ARRVAL(copy), key, &value);
	}

	zend_update_property(eventloop_invalid_callback_error_ce, Z_OBJ_P(ZEND_THIS), "info", sizeof("info") - 1, &copy);

	raw = zend_read_property(eventloop_invalid_callback_error_ce, Z_OBJ_P(ZEND_THIS), "rawMessage", sizeof("rawMessage") - 1, 0, &rv);
	ZVAL_DEREF(raw);
	if (Z_TYPE_P(raw) == IS_STRING) {
		smart_str_append(&str, Z_STR_P(raw));
	}

	ZEND_HASH_FOREACH_STR_KEY_VAL(Z_ARRVAL(copy), info_key, info_message) {
		zend_string *value = zval_get_string(info_message);

		smart_str_appends(&str, "\r\n\r\n");
		if (info_key) {
			smart_str_append(&str, info_key);
		}
		smart_str_appends(&str, ": ");
		smart_str_append(&str, value);
		zend_string_release(value);
	} ZEND_HASH_FOREACH_END();

	zval_ptr_dtor(&copy);

	smart_str_0(&str);
	zend_update_property_str(zend_ce_error, Z_OBJ_P(ZEND_THIS), "message", sizeof("message") - 1,
		str.s ? str.s : ZSTR_EMPTY_ALLOC());
	smart_str_free(&str);
}
/* }}} */

/* {{{ Kinetis\EventLoop\UncaughtThrowable */
static void eventloop_uncaught_throwable_init(zend_object *obj, const char *format, zval *closure, zend_object *previous)
{
	zend_string *class_name = zend_string_dup(previous->ce->name, 0);
	zend_string *description = eventloop_closure_description(closure);
	zval rv, *prev_message, args[3];
	zend_string *message, *suffix;
	size_t i;

	/* Replace NUL-byte in anonymous class name */
	for (i = 0; i < ZSTR_LEN(class_name); i++) {
		if (ZSTR_VAL(class_name)[i] == '\0') {
			ZSTR_VAL(class_name)[i] = '@';
		}
	}

	prev_message = zend_read_property_ex(
		instanceof_function(previous->ce, zend_ce_exception) ? zend_ce_exception : zend_ce_error,
		previous, ZSTR_KNOWN(ZEND_STR_MESSAGE), 1, &rv);
	ZVAL_DEREF(prev_message);

	if (Z_TYPE_P(prev_message) == IS_STRING && Z_STRLEN_P(prev_message) > 0) {
		suffix = zend_strpprintf(0, ": %s", Z_STRVAL_P(prev_message));
	} else {
		suffix = ZSTR_EMPTY_ALLOC();
	}

	message = zend_strpprintf(0, format, ZSTR_VAL(class_name), ZSTR_VAL(description), ZSTR_VAL(suffix));

	ZVAL_STR(&args[0], message);
	ZVAL_LONG(&args[1], 0);
	ZVAL_OBJ(&args[2], previous);
	zend_call_known_instance_method(zend_ce_error->constructor, obj, NULL, 3, args);

	zend_string_release(message);
	zend_string_release(suffix);
	zend_string_release(description);
	zend_string_release(class_name);
}

#define EVENTLOOP_UNCAUGHT_CALLBACK_FORMAT \
	"Uncaught %s thrown in event loop callback %s; use Kinetis\\EventLoop::setErrorHandler() to gracefully handle such exceptions%s"
#define EVENTLOOP_UNCAUGHT_HANDLER_FORMAT \
	"Uncaught %s thrown in event loop error handler %s%s"

void eventloop_uncaught_throwable_create(zval *out, bool error_handler, zval *closure, zend_object *previous)
{
	object_init_ex(out, eventloop_uncaught_throwable_ce);
	eventloop_uncaught_throwable_init(Z_OBJ_P(out),
		error_handler ? EVENTLOOP_UNCAUGHT_HANDLER_FORMAT : EVENTLOOP_UNCAUGHT_CALLBACK_FORMAT,
		closure, previous);
}

ZEND_METHOD(Kinetis_EventLoop_UncaughtThrowable, throwingCallback)
{
	zval *closure, *previous;

	ZEND_PARSE_PARAMETERS_START(2, -1)
		Z_PARAM_OBJECT_OF_CLASS(closure, zend_ce_closure)
		Z_PARAM_OBJECT_OF_CLASS(previous, zend_ce_throwable)
	ZEND_PARSE_PARAMETERS_END();

	eventloop_uncaught_throwable_create(return_value, false, closure, Z_OBJ_P(previous));
}

ZEND_METHOD(Kinetis_EventLoop_UncaughtThrowable, throwingErrorHandler)
{
	zval *closure, *previous;

	ZEND_PARSE_PARAMETERS_START(2, -1)
		Z_PARAM_OBJECT_OF_CLASS(closure, zend_ce_closure)
		Z_PARAM_OBJECT_OF_CLASS(previous, zend_ce_throwable)
	ZEND_PARSE_PARAMETERS_END();

	eventloop_uncaught_throwable_create(return_value, true, closure, Z_OBJ_P(previous));
}

ZEND_METHOD(Kinetis_EventLoop_UncaughtThrowable, __construct)
{
	zend_string *message;
	zval *closure, *previous;

	ZEND_PARSE_PARAMETERS_START(3, -1)
		Z_PARAM_STR(message)
		Z_PARAM_OBJECT_OF_CLASS(closure, zend_ce_closure)
		Z_PARAM_OBJECT_OF_CLASS(previous, zend_ce_throwable)
	ZEND_PARSE_PARAMETERS_END();

	eventloop_uncaught_throwable_init(Z_OBJ_P(ZEND_THIS), ZSTR_VAL(message), closure, Z_OBJ_P(previous));
}

void eventloop_throw_unsupported_feature(const char *format, ...)
{
	va_list args;
	zend_string *message;

	va_start(args, format);
	message = zend_vstrpprintf(0, format, args);
	va_end(args);

	zend_throw_exception(eventloop_unsupported_feature_ce, ZSTR_VAL(message), 0);
	zend_string_release(message);
}
/* }}} */

/* {{{ Kinetis\EventLoop\FiberLocal */
void eventloop_fiber_local_clear(void)
{
	zval *storage, *main_fiber;
	zend_object *fiber;

	storage = eventloop_static_slot(eventloop_fiber_local_ce, eventloop_fiber_local_storage_prop);
	if (Z_TYPE_P(storage) != IS_OBJECT) {
		return;
	}

	fiber = eventloop_current_fiber();
	if (!fiber) {
		main_fiber = eventloop_static_slot(eventloop_fiber_local_ce, eventloop_fiber_local_main_prop);
		if (Z_TYPE_P(main_fiber) != IS_OBJECT) {
			return;
		}
		fiber = Z_OBJ_P(main_fiber);
	}

	eventloop_weakmap_unset(storage, fiber);
}

/* FiberLocal::getFiberStorage(); out receives a new reference to the WeakMap. */
static bool eventloop_fiber_local_storage(zval *out)
{
	zend_object *fiber = eventloop_current_fiber();
	zval *storage, rv, *existing;

	if (!fiber) {
		zval *main_fiber = eventloop_static_slot(eventloop_fiber_local_ce, eventloop_fiber_local_main_prop);

		if (Z_TYPE_P(main_fiber) != IS_OBJECT) {
			/* Dummy fiber for main, as we need some object for the WeakMap */
			zval closure, created;

			eventloop_method_closure(&closure, eventloop_callback_fiber_ce, "mainfiber", NULL);
			if (!eventloop_fiber_create(&created, &closure)) {
				zval_ptr_dtor(&closure);
				return false;
			}
			zval_ptr_dtor(&closure);
			eventloop_static_assign(main_fiber, &created);
			zval_ptr_dtor(&created);
		}
		fiber = Z_OBJ_P(main_fiber);
	}

	storage = eventloop_static_slot(eventloop_fiber_local_ce, eventloop_fiber_local_storage_prop);
	if (Z_TYPE_P(storage) != IS_OBJECT) {
		zval map;

		object_init_ex(&map, eventloop_weakmap_ce);
		eventloop_static_assign(storage, &map);
		zval_ptr_dtor(&map);
	}

	existing = eventloop_weakmap_get(storage, fiber, &rv);
	if (existing && Z_TYPE_P(existing) == IS_OBJECT) {
		ZVAL_COPY(out, existing);
		if (existing == &rv) {
			zval_ptr_dtor(&rv);
		}
		return true;
	}
	if (existing == &rv) {
		zval_ptr_dtor(&rv);
	}

	object_init_ex(out, eventloop_weakmap_ce);
	eventloop_weakmap_set(storage, fiber, out);

	return !EG(exception);
}

ZEND_METHOD(Kinetis_EventLoop_FiberLocal, clear)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	eventloop_fiber_local_clear();
}

ZEND_METHOD(Kinetis_EventLoop_FiberLocal, __construct)
{
	zval *initializer;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_OBJECT_OF_CLASS(initializer, zend_ce_closure)
	ZEND_PARSE_PARAMETERS_END();

	zend_update_property(eventloop_fiber_local_ce, Z_OBJ_P(ZEND_THIS), "initializer", sizeof("initializer") - 1, initializer);
}

ZEND_METHOD(Kinetis_EventLoop_FiberLocal, set)
{
	zval *value, storage, wrapped;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_ZVAL(value)
	ZEND_PARSE_PARAMETERS_END();

	if (!eventloop_fiber_local_storage(&storage)) {
		RETURN_THROWS();
	}

	array_init_size(&wrapped, 1);
	Z_TRY_ADDREF_P(value);
	add_next_index_zval(&wrapped, value);
	eventloop_weakmap_set(&storage, Z_OBJ_P(ZEND_THIS), &wrapped);
	zval_ptr_dtor(&wrapped);
	zval_ptr_dtor(&storage);
}

ZEND_METHOD(Kinetis_EventLoop_FiberLocal, unset)
{
	zval storage;

	EVENTLOOP_PARSE_PARAMETERS_NONE();

	if (!eventloop_fiber_local_storage(&storage)) {
		RETURN_THROWS();
	}

	eventloop_weakmap_unset(&storage, Z_OBJ_P(ZEND_THIS));
	zval_ptr_dtor(&storage);
}

ZEND_METHOD(Kinetis_EventLoop_FiberLocal, get)
{
	zval storage, rv, *entry, *value;

	EVENTLOOP_PARSE_PARAMETERS_NONE();

	if (!eventloop_fiber_local_storage(&storage)) {
		RETURN_THROWS();
	}

	entry = eventloop_weakmap_get(&storage, Z_OBJ_P(ZEND_THIS), &rv);
	if (!entry) {
		zval prop_rv, *initializer, result, wrapped;

		initializer = zend_read_property(eventloop_fiber_local_ce, Z_OBJ_P(ZEND_THIS),
			"initializer", sizeof("initializer") - 1, 0, &prop_rv);
		ZVAL_DEREF(initializer);
		if (Z_TYPE_P(initializer) != IS_OBJECT) {
			zval_ptr_dtor(&storage);
			RETURN_THROWS();
		}

		ZVAL_UNDEF(&result);
		eventloop_call_closure(initializer, &result, 0, NULL);
		if (EG(exception)) {
			zval_ptr_dtor(&result);
			zval_ptr_dtor(&storage);
			RETURN_THROWS();
		}

		array_init_size(&wrapped, 1);
		add_next_index_zval(&wrapped, &result);
		eventloop_weakmap_set(&storage, Z_OBJ_P(ZEND_THIS), &wrapped);
		zval_ptr_dtor(&wrapped);

		entry = eventloop_weakmap_get(&storage, Z_OBJ_P(ZEND_THIS), &rv);
	}

	if (entry && Z_TYPE_P(entry) == IS_ARRAY && (value = zend_hash_index_find(Z_ARRVAL_P(entry), 0))) {
		RETVAL_COPY_DEREF(value);
	}

	if (entry == &rv) {
		zval_ptr_dtor(&rv);
	}
	zval_ptr_dtor(&storage);
}

ZEND_METHOD(Kinetis_EventLoop_Internal_CallbackFiber, mainFiber)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	/* dummy fiber for main, as we need some object for the WeakMap */
}
/* }}} */

/* {{{ Kinetis\EventLoop\DriverFactory */
static bool eventloop_getenv_truthy(const char *name, size_t len, zval *value)
{
	zval arg;

	ZVAL_STRINGL(&arg, name, len);
	ZVAL_UNDEF(value);
	eventloop_call_function("getenv", sizeof("getenv") - 1, value, 1, &arg);
	zval_ptr_dtor(&arg);

	return Z_TYPE_P(value) != IS_UNDEF && zend_is_true(value);
}

static bool eventloop_driver_factory_create(zval *return_value)
{
	zval env, driver;

	ZVAL_UNDEF(&driver);

	if (eventloop_getenv_truthy("KINETIS_EVENTLOOP_DRIVER", sizeof("KINETIS_EVENTLOOP_DRIVER") - 1, &env)) {
		zend_string *name = zval_get_string(&env);
		zend_class_entry *ce = zend_lookup_class(name);

		if (!ce) {
			if (!EG(exception)) {
				zend_throw_error(NULL, "Driver '%s' does not exist.", ZSTR_VAL(name));
			}
			zend_string_release(name);
			zval_ptr_dtor(&env);
			return false;
		}

		if (ce == eventloop_driver_ce || !instanceof_function(ce, eventloop_driver_ce)) {
			zend_throw_error(NULL, "Driver '%s' is not a subclass of '%s'.", ZSTR_VAL(name), ZSTR_VAL(eventloop_driver_ce->name));
			zend_string_release(name);
			zval_ptr_dtor(&env);
			return false;
		}

		zend_string_release(name);

		if (object_init_ex(&driver, ce) != SUCCESS) {
			zval_ptr_dtor(&env);
			return false;
		}
		{
			zend_function *constructor = Z_OBJ_HT(driver)->get_constructor(Z_OBJ(driver));
			if (constructor) {
				zend_call_known_instance_method(constructor, Z_OBJ(driver), NULL, 0, NULL);
			}
		}
		if (EG(exception)) {
			zval_ptr_dtor(&driver);
			zval_ptr_dtor(&env);
			return false;
		}
	} else if (!eventloop_driver_create(&driver, eventloop_native_driver_ce)) {
		zval_ptr_dtor(&env);
		return false;
	}

	zval_ptr_dtor(&env);

	if (eventloop_getenv_truthy("KINETIS_EVENTLOOP_DRIVER_DEBUG_TRACE", sizeof("KINETIS_EVENTLOOP_DRIVER_DEBUG_TRACE") - 1, &env)) {
		zval tracing;

		object_init_ex(&tracing, eventloop_tracing_driver_ce);
		zend_call_known_instance_method_with_1_params(eventloop_tracing_driver_ce->constructor, Z_OBJ(tracing), NULL, &driver);
		zval_ptr_dtor(&driver);
		ZVAL_COPY_VALUE(&driver, &tracing);
	}

	zval_ptr_dtor(&env);

	if (EG(exception)) {
		zval_ptr_dtor(&driver);
		return false;
	}

	ZVAL_COPY_VALUE(return_value, &driver);
	return true;
}

ZEND_METHOD(Kinetis_EventLoop_DriverFactory, create)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();

	if (!eventloop_driver_factory_create(return_value)) {
		RETURN_THROWS();
	}
}
/* }}} */

/* {{{ Kinetis\EventLoop facade */
zval *eventloop_event_loop_driver_slot(void)
{
	return eventloop_static_slot(eventloop_event_loop_ce, eventloop_event_loop_driver_prop);
}

static bool eventloop_driver_zv_is_running(zval *driver, bool *running)
{
	eventloop_driver *d = eventloop_driver_native(driver);
	zval retval;

	if (d) {
		*running = eventloop_driver_is_running(d);
		return true;
	}

	ZVAL_UNDEF(&retval);
	eventloop_call_method(Z_OBJ_P(driver), "isRunning", sizeof("isRunning") - 1, &retval, 0, NULL);
	if (EG(exception)) {
		zval_ptr_dtor(&retval);
		return false;
	}

	*running = zend_is_true(&retval);
	zval_ptr_dtor(&retval);
	return true;
}

static bool eventloop_event_loop_set_driver(zval *driver)
{
	zval *slot = eventloop_event_loop_driver_slot();
	zval dummy;

	if (Z_TYPE_P(slot) == IS_OBJECT) {
		bool running;

		if (!eventloop_driver_zv_is_running(slot, &running)) {
			return false;
		}

		if (running) {
			zend_throw_error(NULL, "Can't swap the event loop driver while the driver is running");
			return false;
		}
	}

	/* Install a driver throwing on activation/dispatch while collecting
	 * garbage, so destructors cannot use the previous driver. */
	if (eventloop_driver_create_gc_dummy(&dummy)) {
		eventloop_static_assign(eventloop_event_loop_driver_slot(), &dummy);
		zval_ptr_dtor(&dummy);

		zend_gc_collect_cycles();
	}

	/* finally */
	eventloop_static_assign(eventloop_event_loop_driver_slot(), driver);

	return !EG(exception);
}

bool eventloop_event_loop_get_driver(zval **driver)
{
	zval *slot = eventloop_event_loop_driver_slot();

	if (EXPECTED(Z_TYPE_P(slot) == IS_OBJECT)) {
		*driver = slot;
		return true;
	}

	{
		zval created;
		bool ok;

		if (!eventloop_driver_factory_create(&created)) {
			return false;
		}

		ok = eventloop_event_loop_set_driver(&created);
		zval_ptr_dtor(&created);
		if (!ok) {
			return false;
		}
	}

	*driver = eventloop_event_loop_driver_slot();
	return Z_TYPE_P(*driver) == IS_OBJECT;
}

/* Forwards a facade call to a userland (or tracing) driver. */
static void eventloop_facade_forward(zval *driver, const char *method, size_t len, zval *return_value, uint32_t argc, zval *argv)
{
	zval copy;

	ZVAL_COPY(&copy, driver);
	eventloop_call_method(Z_OBJ(copy), method, len, return_value, argc, argv);
	zval_ptr_dtor(&copy);
}

#define EVENTLOOP_FACADE_DRIVER(driver) \
	zval *driver; \
	if (UNEXPECTED(!eventloop_event_loop_get_driver(&driver))) { \
		RETURN_THROWS(); \
	}

#define EVENTLOOP_FACADE_FORWARD(driver, name, argc, argv) \
	eventloop_facade_forward(driver, name, sizeof(name) - 1, return_value, argc, argv)

ZEND_METHOD(Kinetis_EventLoop, setDriver)
{
	zval *driver;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_OBJECT_OF_CLASS(driver, eventloop_driver_ce)
	ZEND_PARSE_PARAMETERS_END();

	eventloop_event_loop_set_driver(driver);
}

ZEND_METHOD(Kinetis_EventLoop, queue)
{
	zval *closure, *args = NULL;
	uint32_t argc = 0;
	eventloop_driver *d;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_OBJECT_OF_CLASS(closure, zend_ce_closure)
		Z_PARAM_VARIADIC('*', args, argc)
	ZEND_PARSE_PARAMETERS_END();

	{
		EVENTLOOP_FACADE_DRIVER(driver);

		if ((d = eventloop_driver_native(driver))) {
			eventloop_driver_queue(d, closure, argc, args);
			return;
		}

		EVENTLOOP_FACADE_FORWARD(driver, "queue", ZEND_NUM_ARGS(), ZEND_CALL_ARG(execute_data, 1));
	}
}

ZEND_METHOD(Kinetis_EventLoop, defer)
{
	eventloop_driver *d;
	EVENTLOOP_CB_ARGS(cb, EVENTLOOP_CB_DEFER);

	{
		EVENTLOOP_FACADE_DRIVER(driver);

		if ((d = eventloop_driver_native(driver))) {
			RETURN_STR(eventloop_driver_defer(d, cb.closure));
		}

		EVENTLOOP_FACADE_FORWARD(driver, "defer", 1, cb.closure);
	}
}

static void eventloop_facade_timer(INTERNAL_FUNCTION_PARAMETERS, bool repeat)
{
	zval args[2];
	eventloop_driver *d;
	EVENTLOOP_CB_ARGS(cb, repeat ? EVENTLOOP_CB_REPEAT : EVENTLOOP_CB_DELAY);

	{
		EVENTLOOP_FACADE_DRIVER(driver);

		if ((d = eventloop_driver_native(driver))) {
			zend_string *id = eventloop_driver_delay(d, cb.subject.seconds, cb.closure, repeat);
			if (!id) {
				RETURN_THROWS();
			}
			RETURN_STR(id);
		}

		ZVAL_DOUBLE(&args[0], cb.subject.seconds);
		ZVAL_COPY_VALUE(&args[1], cb.closure);
		if (repeat) {
			EVENTLOOP_FACADE_FORWARD(driver, "repeat", 2, args);
		} else {
			EVENTLOOP_FACADE_FORWARD(driver, "delay", 2, args);
		}
	}
}

ZEND_METHOD(Kinetis_EventLoop, delay)
{
	eventloop_facade_timer(INTERNAL_FUNCTION_PARAM_PASSTHRU, false);
}

ZEND_METHOD(Kinetis_EventLoop, repeat)
{
	eventloop_facade_timer(INTERNAL_FUNCTION_PARAM_PASSTHRU, true);
}

static void eventloop_facade_stream(INTERNAL_FUNCTION_PARAMETERS, eventloop_cb_type type)
{
	zval args[2];
	eventloop_driver *d;
	EVENTLOOP_CB_ARGS(cb, type);

	{
		EVENTLOOP_FACADE_DRIVER(driver);

		if ((d = eventloop_driver_native(driver))) {
			RETURN_STR(eventloop_driver_on_stream(d, cb.subject.stream, cb.closure, type));
		}

		ZVAL_COPY_VALUE(&args[0], cb.subject.stream);
		ZVAL_COPY_VALUE(&args[1], cb.closure);
		if (type == EVENTLOOP_CB_READABLE) {
			EVENTLOOP_FACADE_FORWARD(driver, "onReadable", 2, args);
		} else {
			EVENTLOOP_FACADE_FORWARD(driver, "onWritable", 2, args);
		}
	}
}

ZEND_METHOD(Kinetis_EventLoop, onReadable)
{
	eventloop_facade_stream(INTERNAL_FUNCTION_PARAM_PASSTHRU, EVENTLOOP_CB_READABLE);
}

ZEND_METHOD(Kinetis_EventLoop, onWritable)
{
	eventloop_facade_stream(INTERNAL_FUNCTION_PARAM_PASSTHRU, EVENTLOOP_CB_WRITABLE);
}

ZEND_METHOD(Kinetis_EventLoop, onSignal)
{
	zval args[2];
	eventloop_driver *d;
	EVENTLOOP_CB_ARGS(cb, EVENTLOOP_CB_SIGNAL);

	{
		EVENTLOOP_FACADE_DRIVER(driver);

		if ((d = eventloop_driver_native(driver))) {
			zend_string *id = eventloop_driver_on_signal(d, cb.subject.signal, cb.closure);
			if (!id) {
				RETURN_THROWS();
			}
			RETURN_STR(id);
		}

		ZVAL_LONG(&args[0], cb.subject.signal);
		ZVAL_COPY_VALUE(&args[1], cb.closure);
		EVENTLOOP_FACADE_FORWARD(driver, "onSignal", 2, args);
	}
}

typedef enum {
	EVENTLOOP_ID_ENABLE,
	EVENTLOOP_ID_DISABLE,
	EVENTLOOP_ID_CANCEL,
	EVENTLOOP_ID_REFERENCE,
	EVENTLOOP_ID_UNREFERENCE,
	EVENTLOOP_ID_GET_TYPE,
	EVENTLOOP_ID_IS_ENABLED,
	EVENTLOOP_ID_IS_REFERENCED,
} eventloop_id_op;

static const char *eventloop_id_op_names[] = {
	"enable", "disable", "cancel", "reference", "unreference", "getType", "isEnabled", "isReferenced",
};

static void eventloop_facade_id(INTERNAL_FUNCTION_PARAMETERS, eventloop_id_op op)
{
	zend_string *id;
	zval arg;
	eventloop_driver *d;
	eventloop_cb *cb;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_STR(id)
	ZEND_PARSE_PARAMETERS_END();

	{
		EVENTLOOP_FACADE_DRIVER(driver);

		if ((d = eventloop_driver_native(driver))) {
			switch (op) {
				case EVENTLOOP_ID_ENABLE:
					if (!eventloop_driver_enable(d, id)) {
						RETURN_THROWS();
					}
					RETURN_STR_COPY(id);
				case EVENTLOOP_ID_DISABLE:
					eventloop_driver_disable(d, id);
					RETURN_STR_COPY(id);
				case EVENTLOOP_ID_CANCEL:
					eventloop_driver_cancel(d, id);
					return;
				case EVENTLOOP_ID_REFERENCE:
					if (!eventloop_driver_reference(d, id)) {
						RETURN_THROWS();
					}
					RETURN_STR_COPY(id);
				case EVENTLOOP_ID_UNREFERENCE:
					eventloop_driver_unreference(d, id);
					RETURN_STR_COPY(id);
				default:
					break;
			}

			cb = eventloop_driver_find_or_throw(d, id);
			if (!cb) {
				RETURN_THROWS();
			}

			switch (op) {
				case EVENTLOOP_ID_GET_TYPE:
					RETURN_COPY(eventloop_callback_type_case((eventloop_cb_type)cb->type));
				case EVENTLOOP_ID_IS_ENABLED:
					RETURN_BOOL(cb->enabled);
				default:
					RETURN_BOOL(cb->referenced);
			}
		}

		ZVAL_STR(&arg, id);
		eventloop_facade_forward(driver, eventloop_id_op_names[op], strlen(eventloop_id_op_names[op]), return_value, 1, &arg);
	}
}

ZEND_METHOD(Kinetis_EventLoop, enable)
{
	eventloop_facade_id(INTERNAL_FUNCTION_PARAM_PASSTHRU, EVENTLOOP_ID_ENABLE);
}

ZEND_METHOD(Kinetis_EventLoop, disable)
{
	eventloop_facade_id(INTERNAL_FUNCTION_PARAM_PASSTHRU, EVENTLOOP_ID_DISABLE);
}

ZEND_METHOD(Kinetis_EventLoop, cancel)
{
	eventloop_facade_id(INTERNAL_FUNCTION_PARAM_PASSTHRU, EVENTLOOP_ID_CANCEL);
}

ZEND_METHOD(Kinetis_EventLoop, reference)
{
	eventloop_facade_id(INTERNAL_FUNCTION_PARAM_PASSTHRU, EVENTLOOP_ID_REFERENCE);
}

ZEND_METHOD(Kinetis_EventLoop, unreference)
{
	eventloop_facade_id(INTERNAL_FUNCTION_PARAM_PASSTHRU, EVENTLOOP_ID_UNREFERENCE);
}

ZEND_METHOD(Kinetis_EventLoop, getType)
{
	eventloop_facade_id(INTERNAL_FUNCTION_PARAM_PASSTHRU, EVENTLOOP_ID_GET_TYPE);
}

ZEND_METHOD(Kinetis_EventLoop, isEnabled)
{
	eventloop_facade_id(INTERNAL_FUNCTION_PARAM_PASSTHRU, EVENTLOOP_ID_IS_ENABLED);
}

ZEND_METHOD(Kinetis_EventLoop, isReferenced)
{
	eventloop_facade_id(INTERNAL_FUNCTION_PARAM_PASSTHRU, EVENTLOOP_ID_IS_REFERENCED);
}

ZEND_METHOD(Kinetis_EventLoop, setErrorHandler)
{
	zend_object *handler;
	zval arg;
	eventloop_driver *d;

	/* ?Closure: NULL removes the handler. */
	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_OBJ_OF_CLASS_OR_NULL(handler, zend_ce_closure)
	ZEND_PARSE_PARAMETERS_END();

	{
		EVENTLOOP_FACADE_DRIVER(driver);

		if ((d = eventloop_driver_native(driver))) {
			eventloop_driver_set_error_handler(d, handler);
			return;
		}

		if (handler) {
			ZVAL_OBJ(&arg, handler);
		} else {
			ZVAL_NULL(&arg);
		}
		EVENTLOOP_FACADE_FORWARD(driver, "setErrorHandler", 1, &arg);
	}
}

ZEND_METHOD(Kinetis_EventLoop, getErrorHandler)
{
	eventloop_driver *d;

	EVENTLOOP_PARSE_PARAMETERS_NONE();

	{
		EVENTLOOP_FACADE_DRIVER(driver);

		if ((d = eventloop_driver_native(driver))) {
			RETURN_COPY(&d->error_handler);
		}

		EVENTLOOP_FACADE_FORWARD(driver, "getErrorHandler", 0, NULL);
	}
}

ZEND_METHOD(Kinetis_EventLoop, getIdentifiers)
{
	eventloop_driver *d;

	EVENTLOOP_PARSE_PARAMETERS_NONE();

	{
		EVENTLOOP_FACADE_DRIVER(driver);

		if ((d = eventloop_driver_native(driver))) {
			eventloop_driver_get_identifiers(d, return_value);
			return;
		}

		EVENTLOOP_FACADE_FORWARD(driver, "getIdentifiers", 0, NULL);
	}
}

ZEND_METHOD(Kinetis_EventLoop, getDriver)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();

	{
		EVENTLOOP_FACADE_DRIVER(driver);
		RETURN_COPY(driver);
	}
}

ZEND_METHOD(Kinetis_EventLoop, getSuspension)
{
	eventloop_driver *d;

	EVENTLOOP_PARSE_PARAMETERS_NONE();

	{
		EVENTLOOP_FACADE_DRIVER(driver);

		if ((d = eventloop_driver_native(driver))) {
			eventloop_driver_get_suspension(d, return_value);
			return;
		}

		EVENTLOOP_FACADE_FORWARD(driver, "getSuspension", 0, NULL);
	}
}

ZEND_METHOD(Kinetis_EventLoop, run)
{
	eventloop_driver *d;

	EVENTLOOP_PARSE_PARAMETERS_NONE();

	{
		EVENTLOOP_FACADE_DRIVER(driver);

		if ((d = eventloop_driver_native(driver))) {
			zval copy;

			/* Keep the driver alive even if it is swapped while running. */
			ZVAL_COPY(&copy, driver);
			eventloop_driver_run(d);
			zval_ptr_dtor(&copy);
			return;
		}

		EVENTLOOP_FACADE_FORWARD(driver, "run", 0, NULL);
	}
}

ZEND_METHOD(Kinetis_EventLoop, __construct)
{
	EVENTLOOP_PARSE_PARAMETERS_NONE();
	/* intentionally left blank */
}
/* }}} */

/* {{{ Module */
static PHP_GINIT_FUNCTION(kinetis_eventloop)
{
#if defined(COMPILE_DL_KINETIS_EVENTLOOP) && defined(ZTS)
	ZEND_TSRMLS_CACHE_UPDATE();
#endif
	memset(kinetis_eventloop_globals, 0, sizeof(*kinetis_eventloop_globals));
}

static zend_property_info *eventloop_find_property(zend_class_entry *ce, const char *name)
{
	zend_property_info *info = zend_hash_str_find_ptr(&ce->properties_info, name, strlen(name));

	ZEND_ASSERT(info != NULL);
	return info;
}

static void eventloop_set_driver_handlers(zend_class_entry *ce)
{
	ce->create_object = eventloop_abstract_driver_ce->create_object;
	ce->default_object_handlers = &eventloop_driver_handlers;
}

PHP_MINIT_FUNCTION(kinetis_eventloop)
{
	eventloop_callback_type_ce = register_class_Kinetis_EventLoop_CallbackType();
	/* Enums declared in PHP code are final. */
	eventloop_callback_type_ce->ce_flags |= ZEND_ACC_FINAL;
	eventloop_driver_ce = register_class_Kinetis_EventLoop_Driver();
	eventloop_suspension_ce = register_class_Kinetis_EventLoop_Suspension();
	eventloop_event_loop_ce = register_class_Kinetis_EventLoop();
	eventloop_invalid_callback_error_ce = register_class_Kinetis_EventLoop_InvalidCallbackError(zend_ce_error);
	eventloop_uncaught_throwable_ce = register_class_Kinetis_EventLoop_UncaughtThrowable(zend_ce_error);
	eventloop_unsupported_feature_ce = register_class_Kinetis_EventLoop_UnsupportedFeatureException(zend_ce_exception);
	eventloop_fiber_local_ce = register_class_Kinetis_EventLoop_FiberLocal();
	eventloop_driver_factory_ce = register_class_Kinetis_EventLoop_DriverFactory();
	eventloop_abstract_driver_ce = register_class_Kinetis_EventLoop_Internal_AbstractDriver(eventloop_driver_ce);
	eventloop_driver_suspension_ce = register_class_Kinetis_EventLoop_Internal_DriverSuspension(eventloop_suspension_ce);
	eventloop_callback_fiber_ce = register_class_Kinetis_EventLoop_Internal_CallbackFiber();
	eventloop_native_driver_ce = register_class_Kinetis_EventLoop_Driver_NativeDriver(eventloop_abstract_driver_ce);
	eventloop_stream_select_driver_ce = register_class_Kinetis_EventLoop_Driver_StreamSelectDriver(eventloop_abstract_driver_ce);
	eventloop_ev_driver_ce = register_class_Kinetis_EventLoop_Driver_EvDriver(eventloop_abstract_driver_ce);
	eventloop_event_driver_ce = register_class_Kinetis_EventLoop_Driver_EventDriver(eventloop_abstract_driver_ce);
	eventloop_uv_driver_ce = register_class_Kinetis_EventLoop_Driver_UvDriver(eventloop_abstract_driver_ce);
	eventloop_io_poll_driver_ce = register_class_Kinetis_EventLoop_Driver_IoPollDriver(eventloop_abstract_driver_ce);
	eventloop_tracing_driver_ce = register_class_Kinetis_EventLoop_Driver_TracingDriver(eventloop_driver_ce);

	eventloop_driver_minit();
	eventloop_set_driver_handlers(eventloop_native_driver_ce);
	eventloop_set_driver_handlers(eventloop_stream_select_driver_ce);
	eventloop_set_driver_handlers(eventloop_ev_driver_ce);
	eventloop_set_driver_handlers(eventloop_event_driver_ce);
	eventloop_set_driver_handlers(eventloop_uv_driver_ce);
	eventloop_set_driver_handlers(eventloop_io_poll_driver_ce);

	eventloop_suspension_minit();
	eventloop_tracing_minit();
	eventloop_fork_minit();

	eventloop_event_loop_driver_prop = eventloop_find_property(eventloop_event_loop_ce, "driver");
	eventloop_fiber_local_main_prop = eventloop_find_property(eventloop_fiber_local_ce, "mainFiber");
	eventloop_fiber_local_storage_prop = eventloop_find_property(eventloop_fiber_local_ce, "localStorage");

	eventloop_weakmap_ce = zend_hash_str_find_ptr(CG(class_table), "weakmap", sizeof("weakmap") - 1);
	eventloop_fiber_error_ce = zend_hash_str_find_ptr(CG(class_table), "fibererror", sizeof("fibererror") - 1);
	ZEND_ASSERT(eventloop_weakmap_ce && eventloop_fiber_error_ce);

	eventloop_fiber_throw_fn = zend_hash_str_find_ptr(&zend_ce_fiber->function_table, "throw", sizeof("throw") - 1);

	return SUCCESS;
}

PHP_MSHUTDOWN_FUNCTION(kinetis_eventloop)
{
	eventloop_signals_shutdown();
	return SUCCESS;
}

PHP_RINIT_FUNCTION(kinetis_eventloop)
{
	int i;

#if defined(COMPILE_DL_KINETIS_EVENTLOOP) && defined(ZTS)
	ZEND_TSRMLS_CACHE_UPDATE();
#endif

	for (i = 0; i < 6; i++) {
		ZVAL_UNDEF(&EVENTLOOP_G(callback_type_cases)[i]);
	}

	return SUCCESS;
}

/* Besides the versions, the native backends: those built in, in the order a
 * NativeDriver tries them, and the one a new driver would use (the first,
 * or the one KINETIS_EVENTLOOP_NATIVE_BACKEND names). No poller is created here. */
PHP_MINFO_FUNCTION(kinetis_eventloop)
{
	const eventloop_poller_ops *const *pollers = eventloop_native_pollers();
	const eventloop_poller_ops *forced = eventloop_native_poller_from_env();
	smart_str built = {0}, selected = {0};
	size_t i;

	for (i = 0; pollers[i]; i++) {
		if (i > 0) {
			smart_str_appends(&built, ", ");
		}
		smart_str_appends(&built, pollers[i]->name);
	}
	smart_str_0(&built);

	smart_str_appends(&selected, forced ? forced->name : pollers[0]->name);
	if (forced) {
		smart_str_appends(&selected, " (KINETIS_EVENTLOOP_NATIVE_BACKEND)");
	}
	smart_str_0(&selected);

	php_info_print_table_start();
	php_info_print_table_header(2, "Kinetis event loop support", "enabled");
	php_info_print_table_row(2, "Extension version", PHP_KINETIS_EVENTLOOP_VERSION);
	php_info_print_table_row(2, "revolt/event-loop API version", PHP_KINETIS_EVENTLOOP_API_VERSION);
	php_info_print_table_row(2, "Native backends, in order of preference", ZSTR_VAL(built.s));
	php_info_print_table_row(2, "Native backend", ZSTR_VAL(selected.s));
	php_info_print_table_end();

	smart_str_free(&built);
	smart_str_free(&selected);
}

static const zend_module_dep eventloop_deps[] = {
	ZEND_MOD_OPTIONAL("pcntl")
	ZEND_MOD_END
};

zend_module_entry kinetis_eventloop_module_entry = {
	STANDARD_MODULE_HEADER_EX,
	NULL,
	eventloop_deps,
	"kinetis_eventloop",
	NULL,
	PHP_MINIT(kinetis_eventloop),
	PHP_MSHUTDOWN(kinetis_eventloop),
	PHP_RINIT(kinetis_eventloop),
	NULL,
	PHP_MINFO(kinetis_eventloop),
	PHP_KINETIS_EVENTLOOP_VERSION,
	PHP_MODULE_GLOBALS(kinetis_eventloop),
	PHP_GINIT(kinetis_eventloop),
	NULL,
	NULL,
	STANDARD_MODULE_PROPERTIES_EX
};

#ifdef COMPILE_DL_KINETIS_EVENTLOOP
# ifdef ZTS
ZEND_TSRMLS_CACHE_DEFINE()
# endif
ZEND_GET_MODULE(kinetis_eventloop)
#endif
/* }}} */
