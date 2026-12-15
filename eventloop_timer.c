/*
 * Copyright (c) 2026 Alon Noy
 *
 * Binary min-heap of timer callbacks ordered by expiration time.
 *
 * This is a direct port of Kinetis\EventLoop\Internal\TimerQueue, including
 * its sift comparisons, so timers sharing an expiration time fire in the
 * same order as with revolt/event-loop. The queue holds a reference to
 * every callback it contains.
 */

#include "php_kinetis_eventloop.h"

#define TIMER_QUEUE_INITIAL_CAPACITY 16
#define TIMER_NOT_QUEUED UINT32_MAX

static bool timer_queue_grow(eventloop_timer_queue *q)
{
	uint32_t next;

	if (q->capacity == 0) {
		next = TIMER_QUEUE_INITIAL_CAPACITY;
	} else {
		if (UNEXPECTED(q->capacity > UINT32_MAX / 2)) {
			zend_throw_error(NULL, "Event loop timer queue capacity exceeded");
			return false;
		}
		next = q->capacity * 2;
	}

	if (UNEXPECTED((size_t)next > SIZE_MAX / sizeof(eventloop_cb *))) {
		zend_throw_error(NULL, "Event loop timer queue allocation size exceeded");
		return false;
	}

	q->data = safe_erealloc(q->data, next, sizeof(eventloop_cb *), 0);
	q->capacity = next;
	return true;
}

static zend_always_inline void timer_swap(eventloop_timer_queue *q, uint32_t left, uint32_t right)
{
	eventloop_cb *temp = q->data[left];

	q->data[left] = q->data[right];
	q->data[left]->heap_index = left;
	q->data[right] = temp;
	temp->heap_index = right;
}

static void timer_heapify_up(eventloop_timer_queue *q, uint32_t node)
{
	eventloop_cb *entry = q->data[node];
	uint32_t parent;

	while (node != 0 && entry->expiration < q->data[parent = (node - 1) >> 1]->expiration) {
		timer_swap(q, node, parent);
		node = parent;
	}
}

static void timer_heapify_down(eventloop_timer_queue *q, uint32_t node)
{
	uint32_t length = q->size;
	uint32_t child;
	uint32_t swap;

	while ((child = (node << 1) + 1) < length) {
		if (q->data[child]->expiration < q->data[node]->expiration
			&& (child + 1 >= length || q->data[child]->expiration < q->data[child + 1]->expiration)
		) {
			/* Left child is less than parent and right child. */
			swap = child;
		} else if (child + 1 < length && q->data[child + 1]->expiration < q->data[node]->expiration) {
			/* Right child is less than parent and left child. */
			swap = child + 1;
		} else {
			/* Left and right child are greater than parent. */
			break;
		}

		timer_swap(q, node, swap);
		node = swap;
	}
}

/* Removes the node and rebuilds the heap; returns the removed callback,
 * transferring the queue's reference to the caller. */
static eventloop_cb *timer_remove_and_rebuild(eventloop_timer_queue *q, uint32_t node)
{
	uint32_t length = q->size - 1;
	eventloop_cb *removed = q->data[node];
	eventloop_cb *left;

	left = q->data[node] = q->data[length];
	left->heap_index = node;
	removed->heap_index = TIMER_NOT_QUEUED;
	q->size = length;

	if (node < length) {
		/* Don't need to do anything if we removed the last element. */
		if (node > 0 && q->data[node]->expiration < q->data[(node - 1) >> 1]->expiration) {
			timer_heapify_up(q, node);
		} else {
			timer_heapify_down(q, node);
		}
	}

	return removed;
}

void eventloop_timer_queue_init(eventloop_timer_queue *q)
{
	q->data = NULL;
	q->size = 0;
	q->capacity = 0;
}

void eventloop_timer_queue_destroy(eventloop_timer_queue *q)
{
	uint32_t i;
	uint32_t size = q->size;
	eventloop_cb **data = q->data;

	q->data = NULL;
	q->size = 0;
	q->capacity = 0;

	for (i = 0; i < size; i++) {
		data[i]->heap_index = TIMER_NOT_QUEUED;
		eventloop_cb_release(data[i]);
	}

	if (data) {
		efree(data);
	}
}

bool eventloop_timer_queue_insert(eventloop_timer_queue *q, eventloop_cb *cb)
{
	uint32_t node;

	ZEND_ASSERT(cb->heap_index == TIMER_NOT_QUEUED);

	if (q->size >= q->capacity && !timer_queue_grow(q)) {
		return false;
	}

	node = q->size++;
	q->data[node] = cb;
	cb->heap_index = node;
	eventloop_cb_addref(cb);

	timer_heapify_up(q, node);

	return true;
}

void eventloop_timer_queue_remove(eventloop_timer_queue *q, eventloop_cb *cb)
{
	if (cb->heap_index == TIMER_NOT_QUEUED || cb->heap_index >= q->size
		|| q->data[cb->heap_index] != cb) {
		return;
	}

	eventloop_cb_release(timer_remove_and_rebuild(q, cb->heap_index));
}

eventloop_cb *eventloop_timer_queue_extract(eventloop_timer_queue *q, double now)
{
	if (q->size == 0) {
		return NULL;
	}

	if (q->data[0]->expiration > now) {
		return NULL;
	}

	return timer_remove_and_rebuild(q, 0);
}

bool eventloop_timer_queue_peek(const eventloop_timer_queue *q, double *expiration)
{
	if (q->size == 0) {
		return false;
	}

	*expiration = q->data[0]->expiration;
	return true;
}

void eventloop_timer_queue_gc(eventloop_timer_queue *q, zend_get_gc_buffer *buf, uint32_t epoch)
{
	uint32_t i;

	for (i = 0; i < q->size; i++) {
		eventloop_cb *cb = q->data[i];

		if (cb->gc_epoch != epoch) {
			cb->gc_epoch = epoch;
			zend_get_gc_buffer_add_zval(buf, &cb->closure);
		}
	}
}
