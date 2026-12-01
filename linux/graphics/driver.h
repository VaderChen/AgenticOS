#pragma once
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
struct Driver {
  void *library;
  PFN_vkCreateInstance create;
  PFN_vkGetInstanceProcAddr resolve;
};
int driver_open(struct Driver *);
