# Native application display and PCM routing

`<rmi/media_route.h>` is available to ring-3 RMI applications. It does not
initialize hardware, change the PRIME choice, or provide a Linux ABI.

## Display selection

Use `rmi_render_route_query(gpu, -1, &route)` to resolve the current Mesa
PRIME selection and its eligible active monitor. A `device == monitor == -1`
result requests the software surface before GPU initialization or with an
explicit software PRIME selection. A nonnegative pair is a candidate for
an actual hardware lease, not proof that the GL or Vulkan implementation
can open it. If two eligible monitors exist an explicit monitor is required;
if the selected hardware has no usable monitor, the query returns NOENT.
After trusted `gpu-init` discovers connectors, a candidate can be an already
active LuOS-managed monitor or the current DRM console's own, unheld,
non-cloned, full-sized origin-aligned output. A console route remains a hint:
the private lease validates actual DRM master, connector, CRTC, original FB
and active mode again. It does not enable a monitor, select another device,
steal DRM master or take ownership of the console's buffer. An explicitly
held/disabled head cannot be selected as a console route. If console metadata
is locked, the query returns BUSY; applications may retry with bounded backoff.
The legacy `scanout_rgba_target` query uses the same candidate rules, but
automatic selection preserves its prior managed-monitor preference: an existing
unambiguous LuOS-managed output takes precedence over console candidates.
An explicit monitor request remains exact, with no alternate output.

The ring-3 `gpu_route_test` executable in the default `tests` ISO profile
exercises the native RMI methods: run `exec /gpu_route_test software` before
initializing external cards and `exec /gpu_route_test hardware` after a
compatible KMS device and its console are initialized. The latter is a route
query smoke test, not proof of working hardware GL/Vulkan. Both calls must
print `GPU_ROUTE PASS` and exit 0.

Pass the pair to the existing GL/EGL or Vulkan managed surface APIs. Their
owner, capability, format and DRM-lease checks still apply. Read the actual
backend renderer/device facts after opening. The query's generation changes
with the resolved PRIME device. Compare the pair and generation on the
rendering thread and also handle surface revocation or transport errors; close
and recreate the surface and its GPU resources. Do not copy GL/Vulkan handles
between backends or implicitly call the administrative `gpu.init` operation.

## PCM playback

Initialize a `rmi_pcm_sink_t` with the native `audio` space, sample rate and
channel count. Call `rmi_pcm_sink_write` with frame-aligned interleaved S16_LE
PCM chunks of at most 64 KiB from one audio worker. It opens the default
route with device `-1`, bound to an owner-checked token and the resolved
physical device. The token is checked on write and close. A change of default
or of the device-slot generation causes the sink to close/reopen rather than
send old PCM through an unrelated stream. A short write or zero-byte write
means the caller must retain unwritten frames for later.

A temporarily absent device, concurrent exclusive playback or an I/O failure
is reported explicitly. Retry with bounded backoff. Preserve application
mixer state across a reopen. Call `rmi_pcm_sink_close` on shutdown; process
exit also removes the owned lease. `pcm_open(-1, rate, channels)`,
`pcm_write(token, bytes)` and `pcm_close(token)` are the underlying RMI
methods; they are not capture, mixing or a general-purpose audio server.
