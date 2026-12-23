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
