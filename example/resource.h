#ifndef EXAMPLE_RESOURCE_H
#define EXAMPLE_RESOURCE_H

#include <soundio/soundio.h>
#include <stdint.h>
#include <stdbool.h>
#include "log.h"

/// 资源类型
typedef enum {
    RESOURCE_TYPE_SOUNDIO,
    RESOURCE_TYPE_DEVICE,
    RESOURCE_TYPE_OUT_STREAM,
    RESOURCE_TYPE_IN_STREAM,
    RESOURCE_TYPE_RING_BUFFER
} ResourceType;

/// 资源节点结构体
typedef struct ResourceNode {
    void *ptr;
    ResourceType type;
    const char *file;
    int line;
    const char *module;
    struct ResourceNode *next;
} ResourceNode;

/// 初始化资源跟踪系统
void resource_init(void);

/// 注册资源
void* resource_register(void *ptr, ResourceType type, const char *module, const char *file, int line);

/// 注销资源
void resource_unregister(void *ptr);

/// 检查资源泄露
void resource_check_leaks(void);

/// 自动释放包装函数
#define soundio_create_auto(module) soundio_create() ? (struct SoundIo*)resource_register(soundio_create(), RESOURCE_TYPE_SOUNDIO, module, __FILE__, __LINE__) : NULL
#define soundio_get_input_device_auto(soundio, index, module) soundio_get_input_device(soundio, index) ? (struct SoundIoDevice*)resource_register(soundio_get_input_device(soundio, index), RESOURCE_TYPE_DEVICE, module, __FILE__, __LINE__) : NULL
#define soundio_get_output_device_auto(soundio, index, module) soundio_get_output_device(soundio, index) ? (struct SoundIoDevice*)resource_register(soundio_get_output_device(soundio, index), RESOURCE_TYPE_DEVICE, module, __FILE__, __LINE__) : NULL
#define soundio_outstream_create_auto(device, module) soundio_outstream_create(device) ? (struct SoundIoOutStream*)resource_register(soundio_outstream_create(device), RESOURCE_TYPE_OUT_STREAM, module, __FILE__, __LINE__) : NULL
#define soundio_instream_create_auto(device, module) soundio_instream_create(device) ? (struct SoundIoInStream*)resource_register(soundio_instream_create(device), RESOURCE_TYPE_IN_STREAM, module, __FILE__, __LINE__) : NULL
#define soundio_ring_buffer_create_auto(capacity, module) soundio_ring_buffer_create(capacity) ? (struct SoundIoRingBuffer*)resource_register(soundio_ring_buffer_create(capacity), RESOURCE_TYPE_RING_BUFFER, module, __FILE__, __LINE__) : NULL

/// 安全释放宏
#define soundio_destroy_auto(ptr) do { 
    if (ptr) { 
        resource_unregister(ptr); 
        soundio_destroy(ptr); 
        ptr = NULL; 
    } 
} while(0)

#define soundio_device_unref_auto(ptr) do { 
    if (ptr) { 
        resource_unregister(ptr); 
        soundio_device_unref(ptr); 
        ptr = NULL; 
    } 
} while(0)

#define soundio_outstream_destroy_auto(ptr) do { 
    if (ptr) { 
        resource_unregister(ptr); 
        soundio_outstream_destroy(ptr); 
        ptr = NULL; 
    } 
} while(0)

#define soundio_instream_destroy_auto(ptr) do { 
    if (ptr) { 
        resource_unregister(ptr); 
        soundio_instream_destroy(ptr); 
        ptr = NULL; 
    } 
} while(0)

#define soundio_ring_buffer_destroy_auto(ptr) do { 
    if (ptr) { 
        resource_unregister(ptr); 
        soundio_ring_buffer_destroy(ptr); 
        ptr = NULL; 
    } 
} while(0)

#endif // EXAMPLE_RESOURCE_H
