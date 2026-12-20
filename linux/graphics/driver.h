#pragma once
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
struct Driver {
  void *library;
  PFN_vkCreateInstance create;
  PFN_vkGetInstanceProcAddr resolve;
  /* 兩倍縮放管線的驅動限制，零表示沿用裝置公開的上限。 */
  uint32_t double_group_limit;
};
int driver_open(struct Driver *);
