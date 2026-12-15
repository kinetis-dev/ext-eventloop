/*
 * Copyright (c) 2026 Alon Noy
 *
 * Backend of Kinetis\EventLoop\Driver\StreamSelectDriver: a port of
 * revolt/event-loop's StreamSelectDriver. It calls PHP's own
 * stream_select(), pcntl_signal() and pcntl_signal_dispatch() so that the
 * behaviour (buffered streams, EINTR handling, FD_SETSIZE errors, closed
 * resources) is the one of the userland driver.
 */

#include "php_kinetis_eventloop.h"

#include "zend_smart_str.h"

typedef struct _eventloop_stream_select {
	HashTable read_streams;     /* stream id => resource */
	HashTable read_callbacks;   /* stream id => HashTable* of id => eventloop_cb* */
	HashTable write_streams;
	HashTable write_callbacks;
	HashTable signal_callbacks; /* signal => HashTable* of id => eventloop_cb* */
	zend_long *signal_queue;
	uint32_t sq_head;
	uint32_t sq_count;
	uint32_t sq_capacity;
	bool signal_handling;
	bool ignore_result;
	zval error_handler;
} eventloop_stream_select;

#define EVENTLOOP_SS(d) ((eventloop_stream_select *)(d)->backend_data)

static void eventloop_ss_cb_dtor(zval *zv)
{
	eventloop_cb_release(Z_PTR_P(zv));
}

static void eventloop_ss_table_dtor(zval *zv)
{
	HashTable *ht = Z_PTR_P(zv);

	zend_hash_destroy(ht);
	efree(ht);
}

bool eventloop_stream_select_signal_handling(eventloop_driver *d)
{
	return EVENTLOOP_SS(d)->signal_handling;
}

static bool eventloop_function_exists(const char *name)
{
	return zend_hash_str_exists(CG(function_table), name, strlen(name));
}

static bool eventloop_ss_init(eventloop_driver *d)
{
	eventloop_stream_select *s = ecalloc(1, sizeof(eventloop_stream_select));

	zend_hash_init(&s->read_streams, 8, NULL, ZVAL_PTR_DTOR, 0);
	zend_hash_init(&s->read_callbacks, 8, NULL, eventloop_ss_table_dtor, 0);
	zend_hash_init(&s->write_streams, 8, NULL, ZVAL_PTR_DTOR, 0);
	zend_hash_init(&s->write_callbacks, 8, NULL, eventloop_ss_table_dtor, 0);
	zend_hash_init(&s->signal_callbacks, 4, NULL, eventloop_ss_table_dtor, 0);

	s->signal_handling = zend_hash_str_exists(&module_registry, "pcntl", sizeof("pcntl") - 1)
		&& eventloop_function_exists("pcntl_signal_dispatch")
		&& eventloop_function_exists("pcntl_signal");

	/* Internal\CallbackFiber::handleStreamSelectError(), bound to a context owning the driver. */
	eventloop_context_closure(&s->error_handler, EVENTLOOP_CONTEXT_STREAM_SELECT_ERROR, &d->std, NULL, NULL);

	d->backend_data = s;
	return true;
}

static void eventloop_ss_free(eventloop_driver *d)
{
	eventloop_stream_select *s = EVENTLOOP_SS(d);

	if (!s) {
		return;
	}

	zend_hash_destroy(&s->read_callbacks);
	zend_hash_destroy(&s->read_streams);
	zend_hash_destroy(&s->write_callbacks);
	zend_hash_destroy(&s->write_streams);
	zend_hash_destroy(&s->signal_callbacks);
	if (s->signal_queue) {
		efree(s->signal_queue);
	}
	zval_ptr_dtor(&s->error_handler);
	efree(s);

	d->backend_data = NULL;
}

static void eventloop_ss_get_gc(eventloop_driver *d, zend_get_gc_buffer *buf)
{
	eventloop_stream_select *s = EVENTLOOP_SS(d);

	if (s) {
		zend_get_gc_buffer_add_zval(buf, &s->error_handler);
	}
}

/* {{{ Error handler helpers */
static bool eventloop_ss_set_error_handler(zval *handler)
{
	zval retval;

	ZVAL_UNDEF(&retval);
	eventloop_call_function("set_error_handler", sizeof("set_error_handler") - 1, &retval, 1, handler);
	zval_ptr_dtor(&retval);

	return !EG(exception);
}

static void eventloop_ss_restore_error_handler(void)
{
	zval retval;
	zend_object *saved = NULL;

	if (EG(exception)) {
		saved = eventloop_take_exception();
	}

	ZVAL_UNDEF(&retval);
	eventloop_call_function("restore_error_handler", sizeof("restore_error_handler") - 1, &retval, 0, NULL);
	zval_ptr_dtor(&retval);

	if (saved) {
		zval ex;
		ZVAL_OBJ(&ex, saved);
		zend_throw_exception_object(&ex);
	}
}

static void eventloop_ss_static_closure(zval *out, const char *name)
{
	eventloop_method_closure(out, eventloop_callback_fiber_ce, name, NULL);
}
/* }}} */

/* {{{ Signals */
static void eventloop_ss_pcntl_signal(zend_long signal, zval *handler)
{
	zval args[2], retval;

	ZVAL_LONG(&args[0], signal);
	ZVAL_COPY_VALUE(&args[1], handler);
	ZVAL_UNDEF(&retval);
	eventloop_call_function("pcntl_signal", sizeof("pcntl_signal") - 1, &retval, 2, args);
	zval_ptr_dtor(&retval);
}

static void eventloop_ss_activate_signal(eventloop_driver *d, eventloop_cb *cb)
{
	eventloop_stream_select *s = EVENTLOOP_SS(d);
	HashTable *callbacks = zend_hash_index_find_ptr(&s->signal_callbacks, (zend_ulong)cb->signal);

	if (!callbacks) {
		zval error_handler, signal_handler;

		eventloop_ss_static_closure(&error_handler, "throwsignalregistrationerror");
		if (!eventloop_ss_set_error_handler(&error_handler)) {
			zval_ptr_dtor(&error_handler);
			return;
		}
		zval_ptr_dtor(&error_handler);

		eventloop_method_closure(&signal_handler, eventloop_stream_select_driver_ce, "handlesignal", &d->std);
		eventloop_ss_pcntl_signal(cb->signal, &signal_handler);
		zval_ptr_dtor(&signal_handler);

		eventloop_ss_restore_error_handler();

		if (EG(exception)) {
			return;
		}

		callbacks = emalloc(sizeof(HashTable));
		zend_hash_init(callbacks, 2, NULL, eventloop_ss_cb_dtor, 0);
		zend_hash_index_add_new_ptr(&s->signal_callbacks, (zend_ulong)cb->signal, callbacks);
	}

	eventloop_cb_addref(cb);
	zend_hash_update_ptr(callbacks, cb->id, cb);
}

static void eventloop_ss_deactivate_signal(eventloop_driver *d, eventloop_cb *cb)
{
	eventloop_stream_select *s = EVENTLOOP_SS(d);
	HashTable *callbacks = zend_hash_index_find_ptr(&s->signal_callbacks, (zend_ulong)cb->signal);

	if (!callbacks) {
		return;
	}

	zend_hash_del(callbacks, cb->id);

	if (zend_hash_num_elements(callbacks) == 0) {
		zval ignore, sig_dfl, *constant;
		zend_object *saved = NULL;

		zend_hash_index_del(&s->signal_callbacks, (zend_ulong)cb->signal);

		if (EG(exception)) {
			saved = eventloop_take_exception();
		}

		eventloop_ss_static_closure(&ignore, "ignoreerror");
		if (eventloop_ss_set_error_handler(&ignore)) {
			constant = zend_get_constant_str("SIG_DFL", sizeof("SIG_DFL") - 1);
			if (constant) {
				ZVAL_COPY(&sig_dfl, constant);
			} else {
				ZVAL_LONG(&sig_dfl, 0);
			}
			eventloop_ss_pcntl_signal(cb->signal, &sig_dfl);
			zval_ptr_dtor(&sig_dfl);
			eventloop_ss_restore_error_handler();
		}
		zval_ptr_dtor(&ignore);

		if (saved) {
			zval ex;
			ZVAL_OBJ(&ex, saved);
			zend_throw_exception_object(&ex);
		}
	}
}

static void eventloop_ss_destruct(eventloop_driver *d)
{
	eventloop_stream_select *s = EVENTLOOP_SS(d);
	HashTable *callbacks;
	eventloop_cb *cb;
	eventloop_cb **list;
	uint32_t count = 0, i;

	if (!s || zend_hash_num_elements(&s->signal_callbacks) == 0) {
		return;
	}

	ZEND_HASH_FOREACH_PTR(&s->signal_callbacks, callbacks) {
		count += zend_hash_num_elements(callbacks);
	} ZEND_HASH_FOREACH_END();

	list = safe_emalloc(count, sizeof(eventloop_cb *), 0);
	count = 0;
	ZEND_HASH_FOREACH_PTR(&s->signal_callbacks, callbacks) {
		ZEND_HASH_FOREACH_PTR(callbacks, cb) {
			eventloop_cb_addref(cb);
			list[count++] = cb;
		} ZEND_HASH_FOREACH_END();
	} ZEND_HASH_FOREACH_END();

	for (i = 0; i < count; i++) {
		eventloop_ss_deactivate_signal(d, list[i]);
		eventloop_cb_release(list[i]);
	}

	efree(list);
}

ZEND_METHOD(Kinetis_EventLoop_Driver_StreamSelectDriver, handleSignal)
{
	eventloop_driver *d = eventloop_driver_from_obj(Z_OBJ_P(ZEND_THIS));
	eventloop_stream_select *s = EVENTLOOP_SS(d);
	zend_long signal;
	zval *args;
	uint32_t argc;

	ZEND_PARSE_PARAMETERS_START(1, -1)
		Z_PARAM_LONG(signal)
		Z_PARAM_VARIADIC('*', args, argc)
	ZEND_PARSE_PARAMETERS_END();

	(void)args;
	(void)argc;

	if (!s) {
		return;
	}

	/* Queue signals, so we don't suspend inside pcntl_signal_dispatch, which disables signals while it runs */
	if (s->sq_count >= s->sq_capacity) {
		uint32_t capacity = s->sq_capacity ? s->sq_capacity * 2 : 8, i;
		zend_long *queue = safe_emalloc(capacity, sizeof(zend_long), 0);

		for (i = 0; i < s->sq_count; i++) {
			queue[i] = s->signal_queue[(s->sq_head + i) % s->sq_capacity];
		}
		if (s->signal_queue) {
			efree(s->signal_queue);
		}
		s->signal_queue = queue;
		s->sq_capacity = capacity;
		s->sq_head = 0;
	}

	s->signal_queue[(s->sq_head + s->sq_count) % s->sq_capacity] = signal;
	s->sq_count++;
}

ZEND_METHOD(Kinetis_EventLoop_Internal_CallbackFiber, throwSignalRegistrationError)
{
	zend_long error_no;
	zend_string *error_str;
	zval *args;
	uint32_t argc;

	ZEND_PARSE_PARAMETERS_START(2, -1)
		Z_PARAM_LONG(error_no)
		Z_PARAM_STR(error_str)
		Z_PARAM_VARIADIC('*', args, argc)
	ZEND_PARSE_PARAMETERS_END();

	(void)args;
	(void)argc;

	eventloop_throw_unsupported_feature("Failed to register signal handler; Errno: " ZEND_LONG_FMT "; %s",
		error_no, ZSTR_VAL(error_str));
}

ZEND_METHOD(Kinetis_EventLoop_Internal_CallbackFiber, ignoreError)
{
	RETURN_TRUE;
}
/* }}} */

/* {{{ stream_select() error handler */
ZEND_METHOD(Kinetis_EventLoop_Internal_CallbackFiber, handleStreamSelectError)
{
	zend_object *owner;
	eventloop_driver *d;
	zend_long error_no;
	zend_string *message;
	zval *args;
	uint32_t argc;
	static const char eintr_prefix[] = "stream_select(): unable to select [4]: ";
	zend_string *final_message;

	ZEND_PARSE_PARAMETERS_START(2, -1)
		Z_PARAM_LONG(error_no)
		Z_PARAM_STR(message)
		Z_PARAM_VARIADIC('*', args, argc)
	ZEND_PARSE_PARAMETERS_END();

	(void)args;
	(void)argc;

	owner = eventloop_context_owner(Z_OBJ_P(ZEND_THIS), EVENTLOOP_CONTEXT_STREAM_SELECT_ERROR, "handleStreamSelectError");
	if (!owner) {
		RETURN_THROWS();
	}
	d = owner->ce == eventloop_stream_select_driver_ce ? eventloop_driver_from_obj(owner) : NULL;

	/* Casing changed in PHP 8 from 'unable' to 'Unable' */
	if (ZSTR_LEN(message) >= sizeof(eintr_prefix) - 1
		&& zend_binary_strncasecmp(ZSTR_VAL(message), sizeof(eintr_prefix) - 1,
			eintr_prefix, sizeof(eintr_prefix) - 1, sizeof(eintr_prefix) - 1) == 0) { /* EINTR */
		if (d && EVENTLOOP_SS(d)) {
			EVENTLOOP_SS(d)->ignore_result = true;
		}
		return;
	}

	final_message = zend_string_copy(message);

	if (strstr(ZSTR_VAL(message), "FD_SETSIZE")) {
		smart_str normalized = {0};
		size_t i;
		const char *set_to, *high_as;
		static const char expected[] = "stream_select(): You MUST recompile PHP with a larger value of FD_SETSIZE. It is set to ";

		for (i = 0; i < ZSTR_LEN(message); i++) {
			char c = ZSTR_VAL(message)[i];
			if (c == '\r' && i + 1 < ZSTR_LEN(message) && ZSTR_VAL(message)[i + 1] == '\n') {
				smart_str_appendc(&normalized, ' ');
				i++;
			} else if (c == '\n' || c == '\r') {
				smart_str_appendc(&normalized, ' ');
			} else {
				smart_str_appendc(&normalized, c);
			}
		}
		smart_str_0(&normalized);

		zend_string_release(final_message);
		final_message = normalized.s ? normalized.s : ZSTR_EMPTY_ALLOC();

		set_to = strstr(ZSTR_VAL(final_message), expected);
		high_as = strstr(ZSTR_VAL(final_message), ", but you have descriptors numbered at least as high as ");
		if (set_to && high_as) {
			char *end1, *end2;
			const char *high_digits = high_as + strlen(", but you have descriptors numbered at least as high as ");
			long setsize = strtol(set_to + sizeof(expected) - 1, &end1, 10);
			long high = strtol(high_digits, &end2, 10);

			if (end1 == high_as && end2 != high_digits && *end2 == '.') {
				zend_string_release(final_message);
				final_message = zend_strpprintf(0,
					"You have reached the limits of stream_select(). It has a FD_SETSIZE of %ld"
					", but you have file descriptors numbered at least as high as %ld. "
					"You can install one of the extensions listed on https://revolt.run/extensions to support a higher number of "
					"concurrent file descriptors. If a large number of open file descriptors is unexpected, you "
					"might be leaking file descriptors that aren't closed correctly.",
					setsize, high);
			}
		}
	}

	zend_throw_exception(zend_ce_exception, ZSTR_VAL(final_message), error_no);
	zend_string_release(final_message);
}
/* }}} */

/* {{{ Backend operations */
static void eventloop_ss_activate(eventloop_driver *d, eventloop_cb *cb)
{
	eventloop_stream_select *s = EVENTLOOP_SS(d);

	if (EVENTLOOP_CB_IS_STREAM(cb)) {
		HashTable *streams = cb->type == EVENTLOOP_CB_READABLE ? &s->read_streams : &s->write_streams;
		HashTable *all = cb->type == EVENTLOOP_CB_READABLE ? &s->read_callbacks : &s->write_callbacks;
		HashTable *callbacks;
		zval *stream = &cb->stream;
		zend_ulong stream_id;

		ZVAL_DEREF(stream);
		stream_id = Z_TYPE_P(stream) == IS_RESOURCE ? (zend_ulong)Z_RES_HANDLE_P(stream) : (zend_ulong)zval_get_long(stream);

		callbacks = zend_hash_index_find_ptr(all, stream_id);
		if (!callbacks) {
			callbacks = emalloc(sizeof(HashTable));
			zend_hash_init(callbacks, 2, NULL, eventloop_ss_cb_dtor, 0);
			zend_hash_index_add_new_ptr(all, stream_id, callbacks);
		}

		eventloop_cb_addref(cb);
		zend_hash_update_ptr(callbacks, cb->id, cb);

		Z_TRY_ADDREF_P(stream);
		zend_hash_index_update(streams, stream_id, stream);
	} else if (EVENTLOOP_CB_IS_TIMER(cb)) {
		eventloop_timer_queue_insert(&d->timers, cb);
	} else if (cb->type == EVENTLOOP_CB_SIGNAL) {
		eventloop_ss_activate_signal(d, cb);
	} else {
		zend_throw_error(NULL, "Unknown callback type");
	}
}

static void eventloop_ss_deactivate(eventloop_driver *d, eventloop_cb *cb)
{
	eventloop_stream_select *s = EVENTLOOP_SS(d);

	if (EVENTLOOP_CB_IS_STREAM(cb)) {
		HashTable *streams = cb->type == EVENTLOOP_CB_READABLE ? &s->read_streams : &s->write_streams;
		HashTable *all = cb->type == EVENTLOOP_CB_READABLE ? &s->read_callbacks : &s->write_callbacks;
		HashTable *callbacks;
		zval *stream = &cb->stream;
		zend_ulong stream_id;

		ZVAL_DEREF(stream);
		stream_id = Z_TYPE_P(stream) == IS_RESOURCE ? (zend_ulong)Z_RES_HANDLE_P(stream) : (zend_ulong)zval_get_long(stream);

		callbacks = zend_hash_index_find_ptr(all, stream_id);
		if (callbacks) {
			zend_hash_del(callbacks, cb->id);
			if (zend_hash_num_elements(callbacks) == 0) {
				zend_hash_index_del(all, stream_id);
				zend_hash_index_del(streams, stream_id);
			}
		}
	} else if (EVENTLOOP_CB_IS_TIMER(cb)) {
		eventloop_timer_queue_remove(&d->timers, cb);
	} else if (cb->type == EVENTLOOP_CB_SIGNAL) {
		eventloop_ss_deactivate_signal(d, cb);
	}
}

static void eventloop_ss_enqueue_ready(eventloop_driver *d, HashTable *ready, HashTable *all)
{
	zval *stream;

	ZEND_HASH_FOREACH_VAL(ready, stream) {
		HashTable *callbacks;
		eventloop_cb *cb;

		ZVAL_DEREF(stream);
		if (Z_TYPE_P(stream) != IS_RESOURCE) {
			continue;
		}

		callbacks = zend_hash_index_find_ptr(all, (zend_ulong)Z_RES_HANDLE_P(stream));
		if (!callbacks) {
			continue; /* All callbacks disabled. */
		}

		ZEND_HASH_FOREACH_PTR(callbacks, cb) {
			eventloop_driver_enqueue_callback(d, cb);
		} ZEND_HASH_FOREACH_END();
	} ZEND_HASH_FOREACH_END();
}

static void eventloop_ss_usleep(zend_long microseconds)
{
	zval arg, retval;

	ZVAL_LONG(&arg, microseconds);
	ZVAL_UNDEF(&retval);
	eventloop_call_function("usleep", sizeof("usleep") - 1, &retval, 1, &arg);
	zval_ptr_dtor(&retval);
}

static void eventloop_ss_select_streams(eventloop_driver *d, double timeout)
{
	eventloop_stream_select *s = EVENTLOOP_SS(d);

	if (zend_hash_num_elements(&s->read_streams) > 0 || zend_hash_num_elements(&s->write_streams) > 0) {
		zval read, write, except, args[5], retval;
		zval *read_result, *write_result, *except_result;
		int i;

		ZVAL_ARR(&read, zend_array_dup(&s->read_streams));
		ZVAL_ARR(&write, zend_array_dup(&s->write_streams));
#ifdef PHP_WIN32
		/* Failed connection attempts are indicated via except on Windows */
		ZVAL_ARR(&except, zend_array_dup(&s->write_streams));
#else
		ZVAL_NULL(&except);
#endif

		ZVAL_NEW_REF(&args[0], &read);
		ZVAL_NEW_REF(&args[1], &write);
		ZVAL_NEW_REF(&args[2], &except);

		if (timeout >= 0) {
			zend_long seconds = (zend_long)timeout;
			ZVAL_LONG(&args[3], seconds);
			ZVAL_LONG(&args[4], (zend_long)((timeout - (double)seconds) * 1000000));
		} else {
			ZVAL_NULL(&args[3]);
			ZVAL_NULL(&args[4]);
		}

		if (!eventloop_ss_set_error_handler(&s->error_handler)) {
			for (i = 0; i < 3; i++) {
				zval_ptr_dtor(&args[i]);
			}
			return;
		}

		ZVAL_UNDEF(&retval);
		eventloop_call_function("stream_select", sizeof("stream_select") - 1, &retval, 5, args);

		if (EG(exception) && instanceof_function(EG(exception)->ce, zend_ce_value_error)) {
			zend_object *previous = eventloop_take_exception();
			zval error, ctor_args[3];

			object_init_ex(&error, zend_ce_error);
			ZVAL_STRING(&ctor_args[0], "stream_select() failed: ensure all callbacks on closed stream resources are cancelled");
			ZVAL_LONG(&ctor_args[1], 0);
			ZVAL_OBJ(&ctor_args[2], previous);
			zend_call_known_instance_method(zend_ce_error->constructor, Z_OBJ(error), NULL, 3, ctor_args);
			zval_ptr_dtor(&ctor_args[0]);
			OBJ_RELEASE(previous);
			zend_throw_exception_object(&error);
		}

		eventloop_ss_restore_error_handler();

		if (EG(exception)) {
			zval_ptr_dtor(&retval);
			for (i = 0; i < 3; i++) {
				zval_ptr_dtor(&args[i]);
			}
			return;
		}

		if (s->ignore_result || (Z_TYPE(retval) == IS_LONG && Z_LVAL(retval) == 0)) {
			s->ignore_result = false;
		} else if (!zend_is_true(&retval)) {
			zend_throw_exception(zend_ce_exception, "Unknown error during stream_select", 0);
		} else {
			read_result = Z_REFVAL(args[0]);
			write_result = Z_REFVAL(args[1]);
			except_result = Z_REFVAL(args[2]);

			if (Z_TYPE_P(read_result) == IS_ARRAY) {
				eventloop_ss_enqueue_ready(d, Z_ARRVAL_P(read_result), &s->read_callbacks);
			}

			if (Z_TYPE_P(except_result) == IS_ARRAY && Z_TYPE_P(write_result) == IS_ARRAY) {
				zend_ulong key;
				zend_string *skey;
				zval *socket;

				SEPARATE_ARRAY(write_result);
				ZEND_HASH_FOREACH_KEY_VAL(Z_ARRVAL_P(except_result), key, skey, socket) {
					Z_TRY_ADDREF_P(socket);
					if (skey) {
						zend_hash_update(Z_ARRVAL_P(write_result), skey, socket);
					} else {
						zend_hash_index_update(Z_ARRVAL_P(write_result), key, socket);
					}
				} ZEND_HASH_FOREACH_END();
			}

			if (Z_TYPE_P(write_result) == IS_ARRAY) {
				eventloop_ss_enqueue_ready(d, Z_ARRVAL_P(write_result), &s->write_callbacks);
			}
		}

		zval_ptr_dtor(&retval);
		for (i = 0; i < 3; i++) {
			zval_ptr_dtor(&args[i]);
		}
		return;
	}

	if (timeout < 0) { /* Only signal callbacks are enabled, so sleep indefinitely. */
		eventloop_ss_usleep(ZEND_LONG_MAX);
		return;
	}

	if (timeout > 0) { /* Sleep until next timer expires. */
		eventloop_ss_usleep((zend_long)(timeout * 1000000));
	}
}

static void eventloop_ss_dispatch(eventloop_driver *d, bool blocking)
{
	eventloop_stream_select *s = EVENTLOOP_SS(d);
	double timeout = 0.0;
	eventloop_cb *cb;

	if (s->signal_handling) {
		zval retval;

		ZVAL_UNDEF(&retval);
		eventloop_call_function("pcntl_signal_dispatch", sizeof("pcntl_signal_dispatch") - 1, &retval, 0, NULL);
		zval_ptr_dtor(&retval);
		if (EG(exception)) {
			return;
		}

		while (s->sq_count > 0) {
			zend_long signal = s->signal_queue[s->sq_head];
			HashTable *callbacks;

			s->sq_head = (s->sq_head + 1) % s->sq_capacity;
			s->sq_count--;

			callbacks = zend_hash_index_find_ptr(&s->signal_callbacks, (zend_ulong)signal);
			if (callbacks) {
				ZEND_HASH_FOREACH_PTR(callbacks, cb) {
					eventloop_driver_enqueue_callback(d, cb);
				} ZEND_HASH_FOREACH_END();
			}

			blocking = false;
		}
	}

	if (blocking && !eventloop_driver_get_timeout(d, &timeout)) {
		timeout = -1.0;
	}

	eventloop_ss_select_streams(d, blocking ? timeout : 0.0);
	if (EG(exception)) {
		return;
	}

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

ZEND_METHOD(Kinetis_EventLoop_Driver_StreamSelectDriver, __destruct)
{
	eventloop_driver *d = eventloop_driver_from_obj(Z_OBJ_P(ZEND_THIS));

	EVENTLOOP_PARSE_PARAMETERS_NONE();

	if (d->initialized) {
		eventloop_ss_destruct(d);
	}
}

const eventloop_backend eventloop_stream_select_backend = {
	"stream_select",
	eventloop_ss_init,
	NULL, /* StreamSelectDriver::__destruct() */
	eventloop_ss_free,
	eventloop_ss_activate,
	eventloop_ss_deactivate,
	eventloop_ss_dispatch,
	eventloop_ss_get_gc,
	NULL,
};
/* }}} */
