#include "resource.h"
#include <stdlib.h>
#include <string.h>

static ResourceNode *resource_list = NULL;
static bool resource_tracking_enabled = true;

const char *resource_type_str(ResourceType type) {
    switch (type) {
        case RESOURCE_TYPE_SOUNDIO: return "SoundIo";
        case RESOURCE_TYPE_DEVICE: return "SoundIoDevice";
        case RESOURCE_TYPE_OUT_STREAM: return "SoundIoOutStream";
        case RESOURCE_TYPE_IN_STREAM: return "SoundIoInStream";
        case RESOURCE_TYPE_RING_BUFFER: return "SoundIoRingBuffer";
        default: return "Unknown";
    }
}

void resource_init(void) {
    // 注册程序退出时的资源泄露检查
    atexit(resource_check_leaks);
    log_info("resource", "Resource tracking initialized");
}

void* resource_register(void *ptr, ResourceType type, const char *module, const char *file, int line) {
    if (!ptr || !resource_tracking_enabled) {
        return ptr;
    }

    ResourceNode *node = malloc(sizeof(ResourceNode));
    if (!node) {
        log_error("resource", "Failed to allocate memory for resource node");
        return ptr;
    }

    node->ptr = ptr;
    node->type = type;
    node->file = file;
    node->line = line;
    node->module = module;
    node->next = resource_list;
    resource_list = node;

    log_debug(module, "Registered %s resource at %p (created at %s:%d)", resource_type_str(type), ptr, file, line);
    return ptr;
}

void resource_unregister(void *ptr) {
    if (!ptr || !resource_tracking_enabled) {
        return;
    }

    ResourceNode **current = &resource_list;
    while (*current) {
        if ((*current)->ptr == ptr) {
            ResourceNode *temp = *current;
            *current = (*current)->next;
            log_debug(temp->module, "Unregistered %s resource at %p", resource_type_str(temp->type), ptr);
            free(temp);
            return;
        }
        current = &(*current)->next;
    }

    log_warn("resource", "Attempted to unregister unknown resource at %p", ptr);
}

void resource_check_leaks(void) {
    if (!resource_tracking_enabled || !resource_list) {
        return;
    }

    log_warn("resource", "Resource leak detected! The following resources were not properly released:");
    ResourceNode *current = resource_list;
    int leak_count = 0;
    while (current) {
        leak_count++;
        log_warn("resource", "Leaked %s resource at %p (created at %s:%d in module %s)",
                 resource_type_str(current->type), current->ptr, current->file, current->line, current->module);
        current = current->next;
    }
    log_warn("resource", "Total leaked resources: %d", leak_count);

    // 清理剩余资源节点
    current = resource_list;
    while (current) {
        ResourceNode *temp = current;
        current = current->next;
        free(temp);
    }
    resource_list = NULL;
}
