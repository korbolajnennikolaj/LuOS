# Native OpenGL SDK

Use `<rmi/gl_standard.h>` instead of Linux GL/EGL headers. The SDK
exports the Khronos C signatures for the commands listed in
`gl_standard_generated.h`. Its generator reads the OpenGL registry
`gl.xml` and kernel allowlist, not a list of function names with assumed
signatures. Regenerate with `python3 scripts/gen_gl_standard.py gl.xml`.
The SDK uses native librmi.a; no Linux executable or graphics driver is
loaded into the RMI application.

```c
rmi_gl_context_t ctx;
int r = rmi_gl_context_open(&ctx, rmi_import(RMI_NAMED,"gpu"), -1,-1,0);
if (!r) r = rmi_gl_make_current(&ctx);
if (!r) {
    glViewport(0,0,ctx.surface.width,ctx.surface.height);
    glClearColor(0.1f,0.2f,0.3f,1);
    glClear(GL_COLOR_BUFFER_BIT);
    r = rmi_gl_swap_buffers(&ctx);
}
rmi_gl_context_close(&ctx);
```

Open explicitly reserves the display. Device/monitor -1/-1 requests the
software path; a selected GPU/monitor requests a hardware surface. A final
argument of 1 requests a robust compatibility context; 0 requests core.
A context can be current on at most one SDK thread. Release it via
`rmi_gl_make_current(NULL)` before moving it to another thread. This is
an unshared private context; the kernel currently permits one surface
lease, not arbitrary concurrently current contexts. Close on error and
before exit.

`rmi_gl_get_proc_address` returns the standard-signature entry points
available in the transport subset and requested profile; it returns NULL
for unimplemented commands and extension entry points. Backend GL vendor,
renderer, version and shading-language version are obtained from the real
Mesa context; they do not imply that every entry point for that version
is supplied by this transport. No GL extensions are advertised by the SDK.
Check `glGetError()` for GL errors and `rmi_gl_transport_error()` for
a transport failure. Pointer data is copied; vertex and index offsets
must refer to a bound local buffer, including integer vertex attributes. GPU accesses are constrained by the
verified robust context.

The SDK splits large buffer transfers into bounded writes/reads and RGBA/BGRA unsigned-byte
texture uploads and readbacks into bounded tiles/rows. The transport
supports 1, 2 and 4 byte pack/unpack alignment for these 4-byte pixels, no client vertex-array pointers, no raw mapped
driver pointers, and no external memory imports. Shader source input is
bounded to 16 KiB, and the available query pnames, texture formats and
buffer targets are explicitly validated. Shader information logs, uniform
arrays, matrices and uniform blocks, active uniform and attribute reflection
(names up to 4063 bytes plus terminator), checked UBO range binds and buffer copies, samplers, timer/occlusion queries, instanced indexing,
and framebuffer/renderbuffer operations are supported within those bounds.
Compatibility includes scalar fixed-function transforms and immediate-mode
vertices, not client-memory arrays or arbitrary legacy display lists.

The open/current/swap/close operations in this header are native LuOS
operations, not a full EGL 1.5 implementation. EGL device enumeration, independent window
surfaces, context sharing, all GL 3.3/4.x operations, all extensions,
arbitrary texture formats and GL sync object handles are not supplied.
No Khronos CTS conformance is claimed.
