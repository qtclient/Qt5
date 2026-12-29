# WebGPU backend for QRhi

`qtbase/src/gui/rhi/qrhiwebgpu*` draws Qt Quick through the browser's WebGPU, with
`QSG_RHI_BACKEND=webgpu` in the environment. Without it nothing changes: WebGL is the
default. The page asks for the adapter and the device before it starts Qt and passes the
device as `preinitializedWebGPUDevice` (see `page.html`), so it can choose WebGL when there
is none. Needs JSPI: `finish()` waits for the GPU.

- The bindings are Dawn's `emdawnwebgpu`, installed with the kit and linked through `Qt6::Gui`.
- Shaders need WGSL. `qt_add_shaders` makes it in every wasm build (`qsb --wgsl`, with `naga`
  and `spirv-opt` from the host kit). A shader WGSL cannot express is reported when it is baked,
  draws nothing and is logged once; in Qt that is `visualization.vert`, a debug view.
  Shaders that Qt5Compat generates at run time (its blurs) have none either.
- A buffer written inside a pass takes effect for the whole frame, as on Vulkan and Metal.
- There is no `QSGRendererInterface::GraphicsApi` value: the environment selects it.
- No compute, storage buffers, compressed textures or timestamps; 1 or 4 samples.
- Untested: lost devices, resizing, phones.

`run.sh` builds a small Qt Quick page with an installed kit, runs it on both backends in Chrome
and in Safari's engine, and compares the pictures. Expected: under 0.5 % of pixels differ
(rounded rectangle and rotated clip edges).
