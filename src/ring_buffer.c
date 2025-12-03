/*
 * Copyright (c) 2015 Andrew Kelley
 *
 * This file is part of libsoundio, which is MIT licensed.
 * See http://opensource.org/licenses/MIT
 */

#include "ring_buffer.h"
#include "soundio_private.h"
#include "util.h"

#include <stdlib.h>

struct SoundIoRingBuffer *soundio_ring_buffer_create(struct SoundIo *soundio, int requested_capacity) {
    if (requested_capacity <= 0) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "Invalid requested capacity: %d", requested_capacity);
        return NULL;
    }

    struct SoundIoRingBuffer *rb = ALLOCATE(struct SoundIoRingBuffer, 1);

    if (!rb) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "Failed to allocate ring buffer");
        return NULL;
    }

    if (soundio_ring_buffer_init(rb, requested_capacity)) {
        soundio_ring_buffer_destroy(rb);
        return NULL;
    }

    soundio_log(SoundIoLogLevelDebug, "RingBuffer", "Created ring buffer with capacity %d", rb->capacity);
    return rb;
}

void soundio_ring_buffer_destroy(struct SoundIoRingBuffer *rb) {
    if (!rb) {
        soundio_log(SoundIoLogLevelWarn, "RingBuffer", "Attempt to destroy NULL ring buffer");
        return;
    }

    soundio_ring_buffer_deinit(rb);
    free(rb);

    soundio_log(SoundIoLogLevelDebug, "RingBuffer", "Destroyed ring buffer");
}

int soundio_ring_buffer_capacity(struct SoundIoRingBuffer *rb) {
    if (!rb) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "NULL ring buffer pointer in capacity");
        return -1;
    }
    return rb->capacity;
}

char *soundio_ring_buffer_write_ptr(struct SoundIoRingBuffer *rb) {
    if (!rb) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "NULL ring buffer pointer in write_ptr");
        return NULL;
    }

    if (rb->mem.address == NULL) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "Ring buffer memory not initialized in write_ptr");
        return NULL;
    }

    unsigned long write_offset = SOUNDIO_ATOMIC_LOAD(rb->write_offset);
    char *ptr = rb->mem.address + (write_offset % rb->capacity);

    return ptr;
}

void soundio_ring_buffer_advance_write_ptr(struct SoundIoRingBuffer *rb, int count) {
    if (!rb) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "NULL ring buffer pointer in advance_write_ptr");
        return;
    }

    if (count <= 0) {
        soundio_log(SoundIoLogLevelWarn, "RingBuffer", "Attempt to advance write pointer by non-positive count: %d", count);
        return;
    }

    int free_count = soundio_ring_buffer_free_count(rb);
    if (count > free_count) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "Buffer overflow: attempting to write %d bytes, but only %d bytes free", count, free_count);
        // 这里可以选择只写入可用的字节数，或者返回错误
        count = free_count;
    }

    SOUNDIO_ATOMIC_FETCH_ADD(rb->write_offset, count);
    
    int fill_count = soundio_ring_buffer_fill_count(rb);
    if (fill_count < 0) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "Invalid fill count after advance_write_ptr: %d", fill_count);
    }

    soundio_log(SoundIoLogLevelDebug, "RingBuffer", "Advanced write pointer by %d bytes. Fill count: %d", count, fill_count);
}

char *soundio_ring_buffer_read_ptr(struct SoundIoRingBuffer *rb) {
    if (!rb) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "NULL ring buffer pointer in read_ptr");
        return NULL;
    }

    if (rb->mem.address == NULL) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "Ring buffer memory not initialized in read_ptr");
        return NULL;
    }

    unsigned long read_offset = SOUNDIO_ATOMIC_LOAD(rb->read_offset);
    char *ptr = rb->mem.address + (read_offset % rb->capacity);

    return ptr;
}

void soundio_ring_buffer_advance_read_ptr(struct SoundIoRingBuffer *rb, int count) {
    if (!rb) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "NULL ring buffer pointer in advance_read_ptr");
        return;
    }

    if (count <= 0) {
        soundio_log(SoundIoLogLevelWarn, "RingBuffer", "Attempt to advance read pointer by non-positive count: %d", count);
        return;
    }

    int fill_count = soundio_ring_buffer_fill_count(rb);
    if (count > fill_count) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "Buffer underflow: attempting to read %d bytes, but only %d bytes available", count, fill_count);
        // 这里可以选择只读取可用的字节数，或者返回错误
        count = fill_count;
    }

    SOUNDIO_ATOMIC_FETCH_ADD(rb->read_offset, count);
    
    int new_fill_count = soundio_ring_buffer_fill_count(rb);
    if (new_fill_count < 0) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "Invalid fill count after advance_read_ptr: %d", new_fill_count);
    }

    soundio_log(SoundIoLogLevelDebug, "RingBuffer", "Advanced read pointer by %d bytes. Fill count: %d", count, new_fill_count);
}

int soundio_ring_buffer_fill_count(struct SoundIoRingBuffer *rb) {
    if (!rb) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "NULL ring buffer pointer in fill_count");
        return -1;
    }

    // Whichever offset we load first might have a smaller value. So we load
    // the read_offset first.
    unsigned long read_offset = SOUNDIO_ATOMIC_LOAD(rb->read_offset);
    unsigned long write_offset = SOUNDIO_ATOMIC_LOAD(rb->write_offset);
    int count = write_offset - read_offset;

    // 检查是否有异常情况
    if (count < 0) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "Invalid fill count: %d (read_offset: %lu, write_offset: %lu)", count, read_offset, write_offset);
        // 尝试恢复：将写偏移量设置为读偏移量
        SOUNDIO_ATOMIC_STORE(rb->write_offset, read_offset);
        return 0;
    }

    if (count > rb->capacity) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "Fill count exceeds capacity: %d > %d (read_offset: %lu, write_offset: %lu)", count, rb->capacity, read_offset, write_offset);
        // 尝试恢复：将写偏移量设置为读偏移量 + 容量
        SOUNDIO_ATOMIC_STORE(rb->write_offset, read_offset + rb->capacity);
        return rb->capacity;
    }

    return count;
}

int soundio_ring_buffer_free_count(struct SoundIoRingBuffer *rb) {
    if (!rb) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "NULL ring buffer pointer in free_count");
        return -1;
    }

    int fill_count = soundio_ring_buffer_fill_count(rb);
    if (fill_count < 0) {
        return -1;
    }

    int free_count = rb->capacity - fill_count;
    if (free_count < 0) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "Invalid free count: %d (capacity: %d, fill_count: %d)", free_count, rb->capacity, fill_count);
        return 0;
    }

    return free_count;
}

void soundio_ring_buffer_clear(struct SoundIoRingBuffer *rb) {
    if (!rb) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "NULL ring buffer pointer in clear");
        return;
    }

    unsigned long read_offset = SOUNDIO_ATOMIC_LOAD(rb->read_offset);
    SOUNDIO_ATOMIC_STORE(rb->write_offset, read_offset);

    soundio_log(SoundIoLogLevelDebug, "RingBuffer", "Cleared ring buffer");
}

int soundio_ring_buffer_init(struct SoundIoRingBuffer *rb, int requested_capacity) {
    if (!rb) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "NULL ring buffer pointer in init");
        return -1;
    }

    if (requested_capacity <= 0) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "Invalid requested capacity in init: %d", requested_capacity);
        return -1;
    }

    int err;
    if ((err = soundio_os_init_mirrored_memory(&rb->mem, requested_capacity))) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "Failed to initialize mirrored memory: %d", err);
        return err;
    }

    SOUNDIO_ATOMIC_STORE(rb->write_offset, 0);
    SOUNDIO_ATOMIC_STORE(rb->read_offset, 0);
    rb->capacity = rb->mem.capacity;

    soundio_log(SoundIoLogLevelDebug, "RingBuffer", "Initialized ring buffer with capacity %d", rb->capacity);
    return 0;
}

void soundio_ring_buffer_deinit(struct SoundIoRingBuffer *rb) {
    if (!rb) {
        soundio_log(SoundIoLogLevelError, "RingBuffer", "NULL ring buffer pointer in deinit");
        return;
    }

    soundio_os_deinit_mirrored_memory(&rb->mem);
    rb->capacity = 0;

    soundio_log(SoundIoLogLevelDebug, "RingBuffer", "Deinitialized ring buffer");
}
