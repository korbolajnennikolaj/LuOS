# Managed Vulkan queue identity, idle and extension queries

The optional `<rmi/vk_sync_standard.h>` and unified managed dispatcher
expose the exact Khronos procedure signatures for:

* `vkGetDeviceQueue`: the device must already be bound to the managed
  transfer adapter. The queue family must be the one selected by the
  owner surface session, and queue index must be zero. The kernel enters
  that owner session, calls the real `vkGetDeviceQueue` and checks the
  result against its privately retained queue. The application receives
  its existing device-bound local transfer queue wrapper, not the native
  queue handle. Stale or wrong-family lookups leave the output NULL.
* `vkDeviceWaitIdle` and `vkQueueWaitIdle`: the entered owner's actual
  native device/queue is passed to the corresponding Mesa function.
  The transport waits up to five seconds. A timeout or uncertain native
  result retires the exclusive trusted service; the SDK returns an error
  (timeout maps to `VK_ERROR_DEVICE_LOST`, not a successful wait).
  Idle does not reset or free executable command buffers, and does not
  release the resource references retained by command/descriptor objects.
* `vkEnumerateDeviceExtensionProperties`: first checks the live physical
  proxy and its owning surface session. The managed SDK does not advertise
  Vulkan device extensions; the validated enumeration returns zero count
  whether the properties array is supplied or not. An explicit layer name
  returns `VK_ERROR_LAYER_NOT_PRESENT`. This does not expose raw Mesa
  extension enumeration or constitute a Vulkan version/extension claim.

The RMI interface accepts only a session token, operation selector, and
queue-family/index scalars. No remote native object value is provided by
or exposed to the application. Device/physical wrapper status retains the
separate RMI result, including errors for void `vkGetDeviceQueue` calls.

`userspace/rmi/examples/vk_sync_test.c` uses these procedures on the real
software Vulkan surface: valid and invalid queue lookup, real queue and
device idle, zero extension enumeration, unknown layer, then stale
session refusal after surface close. This test is selectable as
`vk_sync_test` in the `tests` initfs profile.
