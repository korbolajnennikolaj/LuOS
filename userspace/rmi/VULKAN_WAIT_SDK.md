# C SDK: Vulkan fence waits

Include `<rmi/vk_wait.h>` when building a C/C++ RMI app with librmi. The header-only wrapper needs no Makefile changes. Use the existing open Vulkan client and remote device/fence handles from that same client:

```c
int32_t vk_result;
int rmi_status = rmi_vk_wait_for_fences(client, device, count, fences,
                                        wait_all, timeout_ns, &vk_result);
```

`fences` is an array of 64-bit remote handle values. `wait_all` is exactly 0 (any) or 1 (all). `timeout_ns=0` issues exactly one poll. A finite timeout measures elapsed monotonic time and passes remaining time, never more than one second, per driver wait. `UINT64_MAX` repeats one-second waits until a non-timeout native result arrives. Each slice contains the whole array; splitting arrays would change any/all semantics, so more than 2871 fences returns `RMI_ERR_TOOBIG` instead. This limit derives from the current kernel VK batch payload.

Return value is transport status only. On `RMI_OK`, `vk_result` receives the actual signed VkResult (including VK_TIMEOUT=2, VK_SUCCESS=0, VK_ERROR_DEVICE_LOST=-4). On an RMI failure, it remains unchanged and no retries are attempted. Use both status channels; never translate a transport timeout into VK_TIMEOUT. A backward clock step returns `RMI_ERR_IO`.

The Mesa worker finishes each slice and is available for other GPU submissions; the wrapper does not issue one indefinite worker-blocking wait. It does not fix RMI's existing shared process buffers or add multithread safety to librmi, guarantee scheduler fairness, or make suspension/clock resolution match a desktop Vulkan loader. The elapsed clock is LuOS `time.monotonic_ns`, backed by TSC or a scheduler tick fallback; scheduling/IPC, driver timeout granularity and any suspend behavior of that clock can affect return latency. The user wrapper cannot preempt a stuck driver. Fence reset/destruction must itself follow Vulkan synchronization requirements; the array is copied once and the caller must keep the remote fence handles valid for the wait duration.

Host test: `sh tests/host/vk_wait_sdk.sh`. The test uses a stubbed RMI transport and clock to check exact wire arguments, any/all, zero, finite, infinite, native errors, transport errors, response shape and clock/count bounds, and compiles a consumer object with freestanding librmi flags. It is not a GPU execution test.
