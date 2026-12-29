// Copyright (C) 2026 qtclient contributors
// SPDX-License-Identifier: LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "qrhiwebgpu_p.h"
#include <QCryptographicHash>
#include <QLoggingCategory>
#include <QWindow>
#include <emscripten.h>

QT_BEGIN_NAMESPACE

using namespace Qt::StringLiterals;

namespace {

template<typename T> constexpr T alignUp(T v, T a) { return (v + a - 1) / a * a; }

wgpu::TextureFormat toFormat(QRhiTexture::Format f, bool srgb)
{
    using F = wgpu::TextureFormat;
    switch (f) {
    case QRhiTexture::RGBA8: return srgb ? F::RGBA8UnormSrgb : F::RGBA8Unorm;
    case QRhiTexture::BGRA8: return srgb ? F::BGRA8UnormSrgb : F::BGRA8Unorm;
    case QRhiTexture::R8:
    case QRhiTexture::RED_OR_ALPHA8: return F::R8Unorm;
    case QRhiTexture::RG8: return F::RG8Unorm;
    case QRhiTexture::RGBA16F: return F::RGBA16Float;
    case QRhiTexture::RGBA32F: return F::RGBA32Float;
    case QRhiTexture::R16F: return F::R16Float;
    case QRhiTexture::R32F: return F::R32Float;
    case QRhiTexture::RGB10A2: return F::RGB10A2Unorm;
    case QRhiTexture::D16: return F::Depth16Unorm;
    case QRhiTexture::D24: return F::Depth24Plus;
    case QRhiTexture::D24S8: return F::Depth24PlusStencil8;
    case QRhiTexture::D32F: return F::Depth32Float;
    default: return F::Undefined;
    }
}

bool isDepth(wgpu::TextureFormat f)
{
    using F = wgpu::TextureFormat;
    return f == F::Depth16Unorm || f == F::Depth24Plus || f == F::Depth24PlusStencil8 || f == F::Depth32Float;
}
bool hasStencil(wgpu::TextureFormat f) { return f == wgpu::TextureFormat::Depth24PlusStencil8; }

wgpu::CompareFunction toCompare(QRhiGraphicsPipeline::CompareOp op)
{
    using C = wgpu::CompareFunction;
    switch (op) {
    case QRhiGraphicsPipeline::Never: return C::Never;
    case QRhiGraphicsPipeline::Less: return C::Less;
    case QRhiGraphicsPipeline::Equal: return C::Equal;
    case QRhiGraphicsPipeline::LessOrEqual: return C::LessEqual;
    case QRhiGraphicsPipeline::Greater: return C::Greater;
    case QRhiGraphicsPipeline::NotEqual: return C::NotEqual;
    case QRhiGraphicsPipeline::GreaterOrEqual: return C::GreaterEqual;
    case QRhiGraphicsPipeline::Always: return C::Always;
    }
    Q_UNREACHABLE_RETURN(C::Always);
}

wgpu::StencilOperation toStencilOp(QRhiGraphicsPipeline::StencilOp op)
{
    using O = wgpu::StencilOperation;
    switch (op) {
    case QRhiGraphicsPipeline::StencilZero: return O::Zero;
    case QRhiGraphicsPipeline::Keep: return O::Keep;
    case QRhiGraphicsPipeline::Replace: return O::Replace;
    case QRhiGraphicsPipeline::IncrementAndClamp: return O::IncrementClamp;
    case QRhiGraphicsPipeline::DecrementAndClamp: return O::DecrementClamp;
    case QRhiGraphicsPipeline::Invert: return O::Invert;
    case QRhiGraphicsPipeline::IncrementAndWrap: return O::IncrementWrap;
    case QRhiGraphicsPipeline::DecrementAndWrap: return O::DecrementWrap;
    }
    Q_UNREACHABLE_RETURN(O::Keep);
}

wgpu::StencilFaceState toStencilFace(const QRhiGraphicsPipeline::StencilOpState &s)
{
    wgpu::StencilFaceState f;
    f.compare = toCompare(s.compareOp);
    f.failOp = toStencilOp(s.failOp);
    f.depthFailOp = toStencilOp(s.depthFailOp);
    f.passOp = toStencilOp(s.passOp);
    return f;
}

wgpu::BlendFactor toBlendFactor(QRhiGraphicsPipeline::BlendFactor f)
{
    using B = wgpu::BlendFactor;
    switch (f) {
    case QRhiGraphicsPipeline::Zero: return B::Zero;
    case QRhiGraphicsPipeline::One: return B::One;
    case QRhiGraphicsPipeline::SrcColor: return B::Src;
    case QRhiGraphicsPipeline::OneMinusSrcColor: return B::OneMinusSrc;
    case QRhiGraphicsPipeline::DstColor: return B::Dst;
    case QRhiGraphicsPipeline::OneMinusDstColor: return B::OneMinusDst;
    case QRhiGraphicsPipeline::SrcAlpha: return B::SrcAlpha;
    case QRhiGraphicsPipeline::OneMinusSrcAlpha: return B::OneMinusSrcAlpha;
    case QRhiGraphicsPipeline::DstAlpha: return B::DstAlpha;
    case QRhiGraphicsPipeline::OneMinusDstAlpha: return B::OneMinusDstAlpha;
    case QRhiGraphicsPipeline::ConstantColor:
    case QRhiGraphicsPipeline::ConstantAlpha: return B::Constant;
    case QRhiGraphicsPipeline::OneMinusConstantColor:
    case QRhiGraphicsPipeline::OneMinusConstantAlpha: return B::OneMinusConstant;
    case QRhiGraphicsPipeline::SrcAlphaSaturate: return B::SrcAlphaSaturated;
    default: qWarning("WebGPU: unsupported blend factor %d", int(f)); return B::One;
    }
}

wgpu::BlendOperation toBlendOp(QRhiGraphicsPipeline::BlendOp op)
{
    using B = wgpu::BlendOperation;
    switch (op) {
    case QRhiGraphicsPipeline::Add: return B::Add;
    case QRhiGraphicsPipeline::Subtract: return B::Subtract;
    case QRhiGraphicsPipeline::ReverseSubtract: return B::ReverseSubtract;
    case QRhiGraphicsPipeline::Min: return B::Min;
    case QRhiGraphicsPipeline::Max: return B::Max;
    }
    Q_UNREACHABLE_RETURN(B::Add);
}

wgpu::BlendComponent toBlend(QRhiGraphicsPipeline::BlendFactor src, QRhiGraphicsPipeline::BlendFactor dst,
                             QRhiGraphicsPipeline::BlendOp op)
{
    wgpu::BlendComponent c;
    c.operation = toBlendOp(op);
    const bool minMax = op == QRhiGraphicsPipeline::Min || op == QRhiGraphicsPipeline::Max;
    c.srcFactor = minMax ? wgpu::BlendFactor::One : toBlendFactor(src);
    c.dstFactor = minMax ? wgpu::BlendFactor::One : toBlendFactor(dst);
    return c;
}

wgpu::VertexFormat toVertexFormat(QRhiVertexInputAttribute::Format f)
{
    using V = wgpu::VertexFormat;
    using A = QRhiVertexInputAttribute;
    switch (f) {
    case A::Float4: return V::Float32x4;
    case A::Float3: return V::Float32x3;
    case A::Float2: return V::Float32x2;
    case A::Float: return V::Float32;
    case A::UNormByte4: return V::Unorm8x4;
    case A::UNormByte2: return V::Unorm8x2;
    case A::UNormByte: return V::Unorm8;
    case A::UInt4: return V::Uint32x4;
    case A::UInt3: return V::Uint32x3;
    case A::UInt2: return V::Uint32x2;
    case A::UInt: return V::Uint32;
    case A::SInt4: return V::Sint32x4;
    case A::SInt3: return V::Sint32x3;
    case A::SInt2: return V::Sint32x2;
    case A::SInt: return V::Sint32;
    case A::Half4: return V::Float16x4;
    case A::Half3: return V::Float16x4; // no 3: the fourth is dropped by the shader's type
    case A::Half2: return V::Float16x2;
    case A::Half: return V::Float16;
    case A::UShort4: return V::Uint16x4;
    case A::UShort3: return V::Uint16x4;
    case A::UShort2: return V::Uint16x2;
    case A::UShort: return V::Uint16;
    case A::SShort4: return V::Sint16x4;
    case A::SShort3: return V::Sint16x4;
    case A::SShort2: return V::Sint16x2;
    case A::SShort: return V::Sint16;
    }
    Q_UNREACHABLE_RETURN(V::Float32x4);
}

wgpu::ShaderStage toStages(QRhiShaderResourceBinding::StageFlags s)
{
    wgpu::ShaderStage r = wgpu::ShaderStage::None;
    if (s.testFlag(QRhiShaderResourceBinding::VertexStage))
        r |= wgpu::ShaderStage::Vertex;
    if (s.testFlag(QRhiShaderResourceBinding::FragmentStage))
        r |= wgpu::ShaderStage::Fragment;
    if (s.testFlag(QRhiShaderResourceBinding::ComputeStage))
        r |= wgpu::ShaderStage::Compute;
    return r;
}

wgpu::Texture attachment(const wgpu::Device &dev, wgpu::TextureFormat format, const QSize &size, int samples,
                         wgpu::TextureUsage extra = wgpu::TextureUsage::None)
{
    wgpu::TextureDescriptor d;
    d.usage = wgpu::TextureUsage::RenderAttachment | extra;
    d.dimension = wgpu::TextureDimension::e2D;
    d.size = { uint32_t(size.width()), uint32_t(size.height()), 1 };
    d.format = format;
    d.sampleCount = uint32_t(samples);
    return dev.CreateTexture(&d);
}

} // namespace

// ---- device ---------------------------------------------------------------------------------

QRhiWebGPU::QRhiWebGPU(QRhiWebGPUInitParams *) : offscreenCb(this) {}

bool QRhiWebGPU::create(QRhi::Flags)
{
    // The page asks for the device before the program starts (asking is asynchronous) and picks
    // another backend when there is none.
    if (!EM_ASM_INT({ return Module['preinitializedWebGPUDevice'] ? 1 : 0; })) {
        qWarning("WebGPU: the page provided no device");
        return false;
    }
    dev = wgpu::Device::Acquire(emscripten_webgpu_get_device());
    queue = dev.GetQueue();
    filterable32F = dev.HasFeature(wgpu::FeatureName::Float32Filterable);
    nativeHandlesStruct.device = dev.Get();
    nativeHandlesStruct.queue = queue.Get();
    return true;
}

void QRhiWebGPU::destroy()
{
    releaseCachedResources();
    enc = nullptr;
    queue = nullptr;
    dev = nullptr;
}

void QRhiWebGPU::releaseCachedResources()
{
    shaderCache.clear();
    layoutCache.clear();
    mipPipelines.clear();
}

QMatrix4x4 QRhiWebGPU::clipSpaceCorrMatrix() const
{
    return QMatrix4x4(1, 0, 0, 0,
                      0, 1, 0, 0,
                      0, 0, 0.5f, 0.5f,
                      0, 0, 0, 1);
}

bool QRhiWebGPU::isTextureFormatSupported(QRhiTexture::Format format, QRhiTexture::Flags flags) const
{
    return toFormat(format, flags.testFlag(QRhiTexture::sRGB)) != wgpu::TextureFormat::Undefined;
}

bool QRhiWebGPU::isFeatureSupported(QRhi::Feature feature) const
{
    switch (feature) {
    case QRhi::MultisampleTexture:
    case QRhi::MultisampleRenderBuffer:
    case QRhi::Instancing:
    case QRhi::NonDynamicUniformBuffers:
    case QRhi::NPOTTextureRepeat:
    case QRhi::RedOrAlpha8IsRed:
    case QRhi::ElementIndexUint:
    case QRhi::BaseVertex:
    case QRhi::BaseInstance:
    case QRhi::ReadBackNonBaseMipLevel:
    case QRhi::TexelFetch:
    case QRhi::RenderToNonBaseMipLevel:
    case QRhi::IntAttributes:
    case QRhi::ScreenSpaceDerivatives:
    case QRhi::ImageDataStride:
    case QRhi::ThreeDimensionalTextures:
    case QRhi::RenderTo3DTextureSlice:
    case QRhi::TextureArrays:
    case QRhi::HalfAttributes:
        return true;
    default:
        return false;
    }
}

int QRhiWebGPU::resourceLimit(QRhi::ResourceLimit limit) const
{
    // The limits every WebGPU device has.
    switch (limit) {
    case QRhi::TextureSizeMin: return 1;
    case QRhi::TextureSizeMax: return 8192;
    case QRhi::MaxColorAttachments: return 4;
    case QRhi::FramesInFlight: return 1;
    case QRhi::MaxAsyncReadbackFrames: return 1;
    case QRhi::TextureArraySizeMax: return 256;
    case QRhi::MaxUniformBufferRange: return 65536;
    case QRhi::MaxVertexInputs: return 16;
    case QRhi::MaxVertexOutputs: return 16;
    default: return 0;
    }
}

QRhiDriverInfo QRhiWebGPU::driverInfo() const
{
    QRhiDriverInfo info;
    info.deviceName = QByteArrayLiteral("WebGPU");
    return info;
}

QRhiStats QRhiWebGPU::statistics()
{
    QRhiStats s;
    s.totalPipelineCreationTime = totalPipelineCreationTime();
    return s;
}

wgpu::CommandEncoder &QRhiWebGPU::encoder()
{
    if (!enc)
        enc = dev.CreateCommandEncoder();
    return enc;
}

void QRhiWebGPU::submit()
{
    if (!enc)
        return;
    const wgpu::CommandBuffer cb = enc.Finish();
    enc = nullptr;
    queue.Submit(1, &cb);
    ++serial;
}

// ---- frames ---------------------------------------------------------------------------------

QRhi::FrameOpResult QRhiWebGPU::beginFrame(QRhiSwapChain *swapChain, QRhi::BeginFrameFlags)
{
    currentSwapChain = QRHI_RES(QWebGPUSwapChain, swapChain);
    return QRhi::FrameOpSuccess;
}

QRhi::FrameOpResult QRhiWebGPU::endFrame(QRhiSwapChain *swapChain, QRhi::EndFrameFlags flags)
{
    auto *sc = QRHI_RES(QWebGPUSwapChain, swapChain);
    if (!flags.testFlag(QRhi::SkipPresent) && sc->surface) {
        wgpu::SurfaceTexture st;
        sc->surface.GetCurrentTexture(&st);
        if (st.texture) {
            wgpu::TexelCopyTextureInfo src, dst;
            src.texture = sc->color;
            dst.texture = st.texture;
            const wgpu::Extent3D size = { qMin(st.texture.GetWidth(), uint32_t(sc->m_currentPixelSize.width())),
                                          qMin(st.texture.GetHeight(), uint32_t(sc->m_currentPixelSize.height())), 1 };
            encoder().CopyTextureToTexture(&src, &dst, &size);
        }
    }
    submit();
    startReadbacks();
    ++sc->frameCount;
    currentSwapChain = nullptr;
    return QRhi::FrameOpSuccess;
}

QRhi::FrameOpResult QRhiWebGPU::beginOffscreenFrame(QRhiCommandBuffer **cb, QRhi::BeginFrameFlags)
{
    *cb = &offscreenCb;
    return QRhi::FrameOpSuccess;
}

QRhi::FrameOpResult QRhiWebGPU::endOffscreenFrame(QRhi::EndFrameFlags)
{
    return finish();
}

QRhi::FrameOpResult QRhiWebGPU::finish()
{
    submit();
    startReadbacks();
    while (mapsInFlight > 0) // the mapping needs the browser's event loop (JSPI suspends here)
        emscripten_sleep(1);
    return QRhi::FrameOpSuccess;
}

// ---- resource updates -----------------------------------------------------------------------

void QRhiWebGPU::upload(QWebGPUTexture *texD, int layer, int level, const QRhiTextureSubresourceUploadDescription &desc)
{
    const QPoint dp = desc.destinationTopLeft();
    const QImage img = desc.image();
    const QByteArray raw = desc.data();
    const uchar *src = nullptr;
    qsizetype bytes = 0;
    quint32 bpl = 0;
    QSize size;
    if (!img.isNull()) {
        const QPoint sp = desc.sourceTopLeft();
        size = desc.sourceSize().isEmpty() ? img.size() - QSize(sp.x(), sp.y()) : desc.sourceSize();
        size = clampedSubResourceUploadSize(size, dp, level, texD->m_pixelSize);
        const int bpp = qMax(1, img.depth() / 8);
        bpl = quint32(img.bytesPerLine());
        src = img.constBits() + sp.y() * img.bytesPerLine() + sp.x() * bpp;
        bytes = img.constBits() + img.sizeInBytes() - src;
    } else if (!raw.isEmpty()) {
        size = desc.sourceSize().isEmpty() ? q->sizeForMipLevel(level, texD->m_pixelSize) : desc.sourceSize();
        if (desc.dataStride())
            bpl = desc.dataStride();
        else
            textureFormatInfo(texD->m_format, size, &bpl, nullptr, nullptr);
        src = reinterpret_cast<const uchar *>(raw.constData());
        bytes = raw.size();
    }
    if (!src || size.isEmpty())
        return;
    wgpu::TexelCopyTextureInfo dst;
    dst.texture = texD->tex;
    dst.mipLevel = uint32_t(level);
    dst.origin = { uint32_t(dp.x()), uint32_t(dp.y()), uint32_t(layer) };
    wgpu::TexelCopyBufferLayout layout;
    layout.bytesPerRow = bpl;
    layout.rowsPerImage = uint32_t(size.height());
    const wgpu::Extent3D extent = { uint32_t(size.width()), uint32_t(size.height()), 1 };
    queue.WriteTexture(&dst, src, size_t(bytes), &layout, &extent);
}

void QRhiWebGPU::generateMips(QWebGPUTexture *texD)
{
    if (!mipShader) {
        static const char wgsl[] = R"(
@group(0) @binding(0) var t: texture_2d<f32>;
@group(0) @binding(1) var s: sampler;
struct V { @builtin(position) p: vec4f, @location(0) uv: vec2f };
@vertex fn vs(@builtin(vertex_index) i: u32) -> V {
  let c = vec2f(f32((i << 1u) & 2u), f32(i & 2u));
  return V(vec4f(c.x * 2.0 - 1.0, 1.0 - c.y * 2.0, 0.0, 1.0), c);
}
@fragment fn fs(v: V) -> @location(0) vec4f { return textureSampleLevel(t, s, v.uv, 0.0); })";
        wgpu::ShaderSourceWGSL src;
        src.code = wgsl;
        wgpu::ShaderModuleDescriptor d;
        d.nextInChain = &src;
        mipShader = dev.CreateShaderModule(&d);
    }
    wgpu::RenderPipeline &ps = mipPipelines[quint32(texD->wformat)];
    if (!ps) {
        wgpu::ColorTargetState ct;
        ct.format = texD->wformat;
        wgpu::FragmentState fs;
        fs.module = mipShader;
        fs.entryPoint = "fs";
        fs.targetCount = 1;
        fs.targets = &ct;
        wgpu::RenderPipelineDescriptor d;
        d.vertex.module = mipShader;
        d.vertex.entryPoint = "vs";
        d.fragment = &fs;
        ps = dev.CreateRenderPipeline(&d);
    }
    wgpu::SamplerDescriptor sd;
    sd.minFilter = sd.magFilter = wgpu::FilterMode::Linear;
    const wgpu::Sampler sampler = dev.CreateSampler(&sd);
    const uint32_t layers = texD->tex.GetDepthOrArrayLayers();
    for (uint32_t layer = 0; layer < layers; ++layer) {
        for (int level = 1; level < texD->mipLevelCount; ++level) {
            wgpu::TextureViewDescriptor vd;
            vd.dimension = wgpu::TextureViewDimension::e2D;
            vd.baseArrayLayer = layer;
            vd.arrayLayerCount = 1;
            vd.mipLevelCount = 1;
            vd.baseMipLevel = uint32_t(level - 1);
            wgpu::BindGroupEntry e[2];
            e[0].binding = 0;
            e[0].textureView = texD->tex.CreateView(&vd);
            e[1].binding = 1;
            e[1].sampler = sampler;
            wgpu::BindGroupDescriptor bd;
            bd.layout = ps.GetBindGroupLayout(0);
            bd.entryCount = 2;
            bd.entries = e;
            vd.baseMipLevel = uint32_t(level);
            wgpu::RenderPassColorAttachment ca;
            ca.view = texD->tex.CreateView(&vd);
            ca.loadOp = wgpu::LoadOp::Clear;
            ca.storeOp = wgpu::StoreOp::Store;
            wgpu::RenderPassDescriptor pd;
            pd.colorAttachmentCount = 1;
            pd.colorAttachments = &ca;
            wgpu::RenderPassEncoder pass = encoder().BeginRenderPass(&pd);
            pass.SetPipeline(ps);
            pass.SetBindGroup(0, dev.CreateBindGroup(&bd));
            pass.Draw(3);
            pass.End();
        }
    }
    markUsed(texD);
}

void QRhiWebGPU::readTexture(const QRhiReadbackDescription &rb, QRhiReadbackResult *result)
{
    auto *texD = QRHI_RES(QWebGPUTexture, rb.texture());
    wgpu::TexelCopyTextureInfo src;
    QRect rect = rb.rect();
    if (texD) {
        if (!rect.isValid())
            rect = QRect({ 0, 0 }, q->sizeForMipLevel(rb.level(), texD->m_pixelSize));
        src.texture = texD->tex;
        src.mipLevel = uint32_t(rb.level());
        result->format = texD->m_format;
    } else {
        Q_ASSERT(currentSwapChain);
        if (!rect.isValid())
            rect = QRect({ 0, 0 }, currentSwapChain->m_currentPixelSize);
        src.texture = currentSwapChain->color;
        result->format = QRhiTexture::BGRA8;
    }
    src.origin = { uint32_t(rect.x()), uint32_t(rect.y()), uint32_t(texD ? rb.layer() : 0) };
    result->pixelSize = rect.size();
    Readback r;
    textureFormatInfo(result->format, rect.size(), &r.bpl, nullptr, nullptr);
    r.srcBpl = alignUp<quint32>(r.bpl, 256);
    r.rows = rect.height();
    r.result = result;
    r.size = r.srcBpl * quint32(r.rows);
    wgpu::BufferDescriptor bd;
    bd.usage = wgpu::BufferUsage::MapRead | wgpu::BufferUsage::CopyDst;
    bd.size = r.size;
    r.buf = dev.CreateBuffer(&bd);
    wgpu::TexelCopyBufferInfo dst;
    dst.buffer = r.buf;
    dst.layout.bytesPerRow = r.srcBpl;
    dst.layout.rowsPerImage = uint32_t(r.rows);
    const wgpu::Extent3D extent = { uint32_t(rect.width()), uint32_t(rect.height()), 1 };
    encoder().CopyTextureToBuffer(&src, &dst, &extent);
    readbacks.append(r);
}

void QRhiWebGPU::startReadbacks()
{
    for (const Readback &r : std::exchange(readbacks, {})) {
        ++mapsInFlight;
        r.buf.MapAsync(wgpu::MapMode::Read, 0, r.size, wgpu::CallbackMode::AllowSpontaneous,
                       [this, r](wgpu::MapAsyncStatus status, wgpu::StringView) {
            if (status == wgpu::MapAsyncStatus::Success) {
                const char *p = static_cast<const char *>(r.buf.GetConstMappedRange(0, r.size));
                r.result->data.resizeForOverwrite(qsizetype(r.bpl) * r.rows);
                for (int y = 0; y < r.rows; ++y)
                    memcpy(r.result->data.data() + qsizetype(y) * r.bpl, p + qsizetype(y) * r.srcBpl, r.bpl);
                r.buf.Unmap();
            }
            --mapsInFlight;
            if (r.result->completed)
                r.result->completed();
        });
    }
}

void QRhiWebGPU::resourceUpdate(QRhiCommandBuffer *, QRhiResourceUpdateBatch *resourceUpdates)
{
    using Batch = QRhiResourceUpdateBatchPrivate;
    Batch *ud = Batch::get(resourceUpdates);
    for (int i = 0; i < ud->activeBufferOpCount; ++i) {
        const Batch::BufferOp &u = ud->bufferOps[i];
        auto *bufD = QRHI_RES(QWebGPUBuffer, u.buf);
        if (u.type == Batch::BufferOp::Read) {
            // Nothing on the GPU writes buffers here (no compute): the shadow is current.
            u.result->data = bufD->shadow.mid(u.offset, u.readSize);
            if (u.result->completed)
                u.result->completed();
        } else {
            bufD->write(u.offset, u.data.constData(), u.data.size());
        }
    }
    for (int i = 0; i < ud->activeTextureOpCount; ++i) {
        const Batch::TextureOp &u = ud->textureOps[i];
        switch (u.type) {
        case Batch::TextureOp::Upload: {
            auto *texD = QRHI_RES(QWebGPUTexture, u.dst);
            submitIfUsed(texD);
            for (int layer = 0; layer < u.subresDesc.size(); ++layer)
                for (int level = 0; level < QRhi::MAX_MIP_LEVELS; ++level)
                    for (const auto &desc : u.subresDesc[layer][level])
                        upload(texD, layer, level, desc);
            break;
        }
        case Batch::TextureOp::Copy: {
            auto *srcD = QRHI_RES(QWebGPUTexture, u.src);
            auto *dstD = QRHI_RES(QWebGPUTexture, u.dst);
            const QPoint sp = u.desc.sourceTopLeft(), dp = u.desc.destinationTopLeft();
            const QSize size = u.desc.pixelSize().isEmpty()
                    ? q->sizeForMipLevel(u.desc.sourceLevel(), srcD->m_pixelSize) : u.desc.pixelSize();
            wgpu::TexelCopyTextureInfo src, dst;
            src.texture = srcD->tex;
            src.mipLevel = uint32_t(u.desc.sourceLevel());
            src.origin = { uint32_t(sp.x()), uint32_t(sp.y()), uint32_t(u.desc.sourceLayer()) };
            dst.texture = dstD->tex;
            dst.mipLevel = uint32_t(u.desc.destinationLevel());
            dst.origin = { uint32_t(dp.x()), uint32_t(dp.y()), uint32_t(u.desc.destinationLayer()) };
            const wgpu::Extent3D extent = { uint32_t(size.width()), uint32_t(size.height()), 1 };
            encoder().CopyTextureToTexture(&src, &dst, &extent);
            markUsed(srcD);
            markUsed(dstD);
            break;
        }
        case Batch::TextureOp::Read:
            readTexture(u.rb, u.result);
            break;
        case Batch::TextureOp::GenMips:
            generateMips(QRHI_RES(QWebGPUTexture, u.dst));
            break;
        }
    }
    ud->free();
}

// ---- passes and draws -----------------------------------------------------------------------

void QRhiWebGPU::beginPass(QRhiCommandBuffer *cb, QRhiRenderTarget *rt, const QColor &clear,
                           const QRhiDepthStencilClearValue &dsClear, QRhiResourceUpdateBatch *resourceUpdates,
                           QRhiCommandBuffer::BeginPassFlags)
{
    if (resourceUpdates)
        resourceUpdate(cb, resourceUpdates);
    auto *cbD = QRHI_RES(QWebGPUCommandBuffer, cb);
    QWebGPURenderTargetData *d;
    if (rt->resourceType() == QRhiResource::TextureRenderTarget) {
        auto *rtD = QRHI_RES(QWebGPUTextureRenderTarget, rt);
        if (!QRhiRenderTargetAttachmentTracker::isUpToDate<QWebGPUTexture, QWebGPURenderBuffer>(rtD->m_desc, rtD->d.currentResIdList))
            rtD->create();
        d = &rtD->d;
    } else {
        d = &QRHI_RES(QWebGPUSwapChainRenderTarget, rt)->d;
    }
    QVarLengthArray<wgpu::RenderPassColorAttachment, 8> colors;
    encoder(); // the serial the uses below belong to
    for (const auto &c : std::as_const(d->colors)) {
        wgpu::RenderPassColorAttachment a;
        a.view = c.view;
        a.resolveTarget = c.resolve;
        a.loadOp = d->preserveColor ? wgpu::LoadOp::Load : wgpu::LoadOp::Clear;
        a.storeOp = c.resolve && !d->preserveColor ? wgpu::StoreOp::Discard : wgpu::StoreOp::Store;
        a.clearValue = { clear.redF(), clear.greenF(), clear.blueF(), clear.alphaF() };
        colors.append(a);
        markUsed(c.tex);
        markUsed(c.resolveTex);
    }
    wgpu::RenderPassDepthStencilAttachment ds;
    wgpu::RenderPassDescriptor pd;
    pd.colorAttachmentCount = size_t(colors.size());
    pd.colorAttachments = colors.constData();
    if (d->ds) {
        const auto load = d->preserveDs ? wgpu::LoadOp::Load : wgpu::LoadOp::Clear;
        ds.view = d->ds;
        ds.depthLoadOp = load;
        ds.depthStoreOp = wgpu::StoreOp::Store;
        ds.depthClearValue = dsClear.depthClearValue();
        if (hasStencil(d->rp->dsFormat)) {
            ds.stencilLoadOp = load;
            ds.stencilStoreOp = wgpu::StoreOp::Store;
            ds.stencilClearValue = dsClear.stencilClearValue();
        }
        pd.depthStencilAttachment = &ds;
        markUsed(d->dsTex);
    }
    cbD->pass = enc.BeginRenderPass(&pd);
    inPass = true;
    cbD->target = d;
    cbD->pipeline = nullptr;
    cbD->variant = -1;
    cbD->scissored = false;
}

void QRhiWebGPU::endPass(QRhiCommandBuffer *cb, QRhiResourceUpdateBatch *resourceUpdates)
{
    auto *cbD = QRHI_RES(QWebGPUCommandBuffer, cb);
    cbD->pass.End();
    cbD->pass = nullptr;
    inPass = false;
    cbD->target = nullptr;
    if (resourceUpdates)
        resourceUpdate(cb, resourceUpdates);
}

void QRhiWebGPU::setGraphicsPipeline(QRhiCommandBuffer *cb, QRhiGraphicsPipeline *ps)
{
    auto *cbD = QRHI_RES(QWebGPUCommandBuffer, cb);
    cbD->pipeline = QRHI_RES(QWebGPUGraphicsPipeline, ps);
    cbD->variant = -1;
    // Scissoring cannot be switched off: a pipeline without it gets the whole target.
    if (cbD->scissored && !ps->flags().testFlag(QRhiGraphicsPipeline::UsesScissor)) {
        cbD->pass.SetScissorRect(0, 0, uint32_t(cbD->target->pixelSize.width()), uint32_t(cbD->target->pixelSize.height()));
        cbD->scissored = false;
    }
}

void QRhiWebGPU::setShaderResources(QRhiCommandBuffer *cb, QRhiShaderResourceBindings *srb, int dynamicOffsetCount,
                                    const QRhiCommandBuffer::DynamicOffset *dynamicOffsets)
{
    auto *cbD = QRHI_RES(QWebGPUCommandBuffer, cb);
    if (!srb)
        srb = cbD->pipeline->m_shaderResourceBindings;
    auto *srbD = QRHI_RES(QWebGPUShaderResourceBindings, srb);
    if (!srbD->sync())
        return;
    for (const auto &b : std::as_const(srbD->sorted)) {
        const auto *d = shaderResourceBindingData(b);
        if (d->type == QRhiShaderResourceBinding::UniformBuffer)
            markUsed(QRHI_RES(QWebGPUBuffer, d->u.ubuf.buf));
        else if (d->type == QRhiShaderResourceBinding::SampledTexture || d->type == QRhiShaderResourceBinding::Texture)
            for (int i = 0; i < d->u.stex.count; ++i)
                markUsed(QRHI_RES(QWebGPUTexture, d->u.stex.texSamplers[i].tex));
    }
    QVarLengthArray<uint32_t, 4> offsets;
    for (int binding : std::as_const(srbD->dynamicBindings)) {
        uint32_t ofs = 0;
        for (int i = 0; i < dynamicOffsetCount; ++i)
            if (dynamicOffsets[i].first == binding)
                ofs = dynamicOffsets[i].second;
        offsets.append(ofs);
    }
    cbD->pass.SetBindGroup(0, srbD->groups[0], size_t(offsets.size()), offsets.constData());
    cbD->pass.SetBindGroup(1, srbD->groups[1]);
}

void QRhiWebGPU::setVertexInput(QRhiCommandBuffer *cb, int startBinding, int bindingCount,
                                const QRhiCommandBuffer::VertexInput *bindings, QRhiBuffer *indexBuf,
                                quint32 indexOffset, QRhiCommandBuffer::IndexFormat indexFormat)
{
    auto *cbD = QRHI_RES(QWebGPUCommandBuffer, cb);
    for (int i = 0; i < bindingCount; ++i) {
        auto *bufD = QRHI_RES(QWebGPUBuffer, bindings[i].first);
        cbD->pass.SetVertexBuffer(uint32_t(startBinding + i), bufD->buf, bindings[i].second);
        markUsed(bufD);
    }
    if (indexBuf) {
        auto *bufD = QRHI_RES(QWebGPUBuffer, indexBuf);
        cbD->pass.SetIndexBuffer(bufD->buf, indexFormat == QRhiCommandBuffer::IndexUInt16 ? wgpu::IndexFormat::Uint16
                                                                                          : wgpu::IndexFormat::Uint32, indexOffset);
        cbD->indexFormat = indexFormat;
        markUsed(bufD);
    }
}

void QRhiWebGPU::setViewport(QRhiCommandBuffer *cb, const QRhiViewport &viewport)
{
    auto *cbD = QRHI_RES(QWebGPUCommandBuffer, cb);
    float x, y, w, h;
    if (!qrhi_toTopLeftRenderTargetRect<UnBounded>(cbD->target->pixelSize, viewport.viewport(), &x, &y, &w, &h))
        return;
    cbD->pass.SetViewport(x, y, w, h, viewport.minDepth(), viewport.maxDepth());
}

void QRhiWebGPU::setScissor(QRhiCommandBuffer *cb, const QRhiScissor &scissor)
{
    auto *cbD = QRHI_RES(QWebGPUCommandBuffer, cb);
    int x, y, w, h;
    if (!qrhi_toTopLeftRenderTargetRect<Bounded>(cbD->target->pixelSize, scissor.scissor(), &x, &y, &w, &h))
        return;
    cbD->pass.SetScissorRect(uint32_t(x), uint32_t(y), uint32_t(w), uint32_t(h));
    cbD->scissored = true;
}

void QRhiWebGPU::setBlendConstants(QRhiCommandBuffer *cb, const QColor &c)
{
    const wgpu::Color color = { c.redF(), c.greenF(), c.blueF(), c.alphaF() };
    QRHI_RES(QWebGPUCommandBuffer, cb)->pass.SetBlendConstant(&color);
}

void QRhiWebGPU::setStencilRef(QRhiCommandBuffer *cb, quint32 refValue)
{
    QRHI_RES(QWebGPUCommandBuffer, cb)->pass.SetStencilReference(refValue);
}

void QRhiWebGPU::prepareDraw(QWebGPUCommandBuffer *cbD, bool indexed)
{
    int variant = 0;
    if (cbD->pipeline->strip && indexed)
        variant = cbD->indexFormat == QRhiCommandBuffer::IndexUInt16 ? 1 : 2;
    if (variant != cbD->variant) {
        cbD->pass.SetPipeline(cbD->pipeline->ps[variant]);
        cbD->variant = variant;
    }
}

void QRhiWebGPU::draw(QRhiCommandBuffer *cb, quint32 vertexCount, quint32 instanceCount, quint32 firstVertex, quint32 firstInstance)
{
    auto *cbD = QRHI_RES(QWebGPUCommandBuffer, cb);
    prepareDraw(cbD, false);
    cbD->pass.Draw(vertexCount, instanceCount, firstVertex, firstInstance);
}

void QRhiWebGPU::drawIndexed(QRhiCommandBuffer *cb, quint32 indexCount, quint32 instanceCount, quint32 firstIndex,
                             qint32 vertexOffset, quint32 firstInstance)
{
    auto *cbD = QRHI_RES(QWebGPUCommandBuffer, cb);
    prepareDraw(cbD, true);
    cbD->pass.DrawIndexed(indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
}

// ---- shaders and layouts --------------------------------------------------------------------

wgpu::ShaderModule QRhiWebGPU::shaderModule(const QRhiShaderStage &stage)
{
    const QShader shader = stage.shader();
    QShaderKey key(QShader::WgslShader, QShaderVersion(100), stage.shaderVariant());
    QByteArray code = shader.shader(key).shader();
    if (code.isEmpty()) {
        // Qt Quick asks again every frame.
        static QSet<QByteArray> told;
        if (!told.contains(shader.serialized()) && (told.insert(shader.serialized()), true))
            qWarning() << "WebGPU: no WGSL (version 100) in the shader, it has" << shader.availableShaders();
        return nullptr;
    }
    const QByteArray hash = QCryptographicHash::hash(code, QCryptographicHash::Sha1);
    if (const auto it = shaderCache.constFind(hash); it != shaderCache.constEnd())
        return *it;
    wgpu::ShaderSourceWGSL src;
    src.code = std::string_view(code.constData(), size_t(code.size()));
    wgpu::ShaderModuleDescriptor d;
    d.nextInChain = &src;
    const wgpu::ShaderModule m = dev.CreateShaderModule(&d);
    if (shaderCache.size() >= MAX_SHADER_CACHE_ENTRIES)
        shaderCache.clear();
    shaderCache.insert(hash, m);
    return m;
}

const QWebGPULayouts &QRhiWebGPU::layoutsFor(const QByteArray &key, const QVarLengthArray<wgpu::BindGroupLayoutEntry, 16> (&entries)[2])
{
    QWebGPULayouts &l = layoutCache[key];
    if (!l.pipeline) {
        for (int g = 0; g < 2; ++g) {
            wgpu::BindGroupLayoutDescriptor d;
            d.entryCount = size_t(entries[g].size());
            d.entries = entries[g].constData();
            l.groups[g] = dev.CreateBindGroupLayout(&d);
        }
        wgpu::PipelineLayoutDescriptor pd;
        pd.bindGroupLayoutCount = 2;
        pd.bindGroupLayouts = l.groups;
        l.pipeline = dev.CreatePipelineLayout(&pd);
    }
    return l;
}

// ---- resources ------------------------------------------------------------------------------

void QWebGPUBuffer::destroy()
{
    if (!buf)
        return;
    buf = nullptr;
    shadow.clear();
    QRHI_RES_RHI(QRhiWebGPU);
    if (rhiD)
        rhiD->unregisterResource(this);
}

bool QWebGPUBuffer::create()
{
    destroy();
    QRHI_RES_RHI(QRhiWebGPU);
    wgpu::BufferDescriptor d;
    d.usage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::CopySrc;
    if (m_usage.testFlag(VertexBuffer))
        d.usage |= wgpu::BufferUsage::Vertex;
    if (m_usage.testFlag(IndexBuffer))
        d.usage |= wgpu::BufferUsage::Index;
    if (m_usage.testFlag(UniformBuffer))
        d.usage |= wgpu::BufferUsage::Uniform;
    if (m_usage.testFlag(StorageBuffer))
        d.usage |= wgpu::BufferUsage::Storage;
    d.size = alignUp<quint32>(qMax<quint32>(m_size, 16), 16);
    buf = rhiD->dev.CreateBuffer(&d);
    shadow.fill('\0', qsizetype(d.size));
    ++generation;
    rhiD->registerResource(this);
    return bool(buf);
}

void QWebGPUBuffer::write(quint32 offset, const char *src, quint32 size)
{
    QRHI_RES_RHI(QRhiWebGPU);
    if (!size)
        return;
    if (src != shadow.constData() + offset)
        memcpy(shadow.data() + offset, src, size);
    rhiD->submitIfUsed(this);
    const quint32 from = offset & ~3u;
    const quint32 to = alignUp<quint32>(offset + size, 4);
    rhiD->queue.WriteBuffer(buf, from, shadow.constData() + from, to - from);
}

char *QWebGPUBuffer::beginFullDynamicBufferUpdateForCurrentFrame() { return shadow.data(); }
void QWebGPUBuffer::endFullDynamicBufferUpdateForCurrentFrame() { write(0, shadow.constData(), m_size); }

void QWebGPURenderBuffer::destroy()
{
    if (!tex)
        return;
    view = nullptr;
    tex = nullptr;
    QRHI_RES_RHI(QRhiWebGPU);
    if (rhiD)
        rhiD->unregisterResource(this);
}

bool QWebGPURenderBuffer::create()
{
    destroy();
    if (m_pixelSize.isEmpty())
        return false;
    QRHI_RES_RHI(QRhiWebGPU);
    samples = rhiD->effectiveSampleCount(m_sampleCount);
    format = m_type == DepthStencil ? wgpu::TextureFormat::Depth24PlusStencil8 : toFormat(backingFormat(), false);
    tex = attachment(rhiD->dev, format, m_pixelSize, samples);
    view = tex.CreateView();
    ++generation;
    rhiD->registerResource(this);
    return bool(tex);
}

QRhiTexture::Format QWebGPURenderBuffer::backingFormat() const
{
    if (m_type != Color)
        return QRhiTexture::UnknownFormat;
    return m_backingFormatHint != QRhiTexture::UnknownFormat ? m_backingFormatHint : QRhiTexture::RGBA8;
}

void QWebGPUTexture::destroy()
{
    if (!tex)
        return;
    view = nullptr;
    tex = nullptr;
    QRHI_RES_RHI(QRhiWebGPU);
    if (rhiD)
        rhiD->unregisterResource(this);
}

bool QWebGPUTexture::create()
{
    destroy();
    QRHI_RES_RHI(QRhiWebGPU);
    const QSize size = m_pixelSize.isEmpty() ? QSize(1, 1) : m_pixelSize;
    const bool cube = m_flags.testFlag(CubeMap), is3D = m_flags.testFlag(ThreeDimensional), array = m_flags.testFlag(TextureArray);
    wformat = toFormat(m_format, m_flags.testFlag(sRGB));
    if (wformat == wgpu::TextureFormat::Undefined) {
        qWarning("WebGPU: unsupported texture format %d", int(m_format));
        return false;
    }
    samples = rhiD->effectiveSampleCount(m_sampleCount);
    mipLevelCount = m_flags.testFlag(MipMapped) ? rhiD->q->mipLevelsForSize(size) : 1;
    wgpu::TextureDescriptor d;
    d.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopySrc | wgpu::TextureUsage::CopyDst;
    if (m_flags.testFlag(RenderTarget) || m_flags.testFlag(UsedWithGenerateMips) || isDepth(wformat) || samples > 1)
        d.usage |= wgpu::TextureUsage::RenderAttachment;
    d.dimension = is3D ? wgpu::TextureDimension::e3D : wgpu::TextureDimension::e2D;
    d.size = { uint32_t(size.width()), uint32_t(size.height()),
               uint32_t(cube ? 6 : is3D ? qMax(1, m_depth) : array ? qMax(1, m_arraySize) : 1) };
    d.format = wformat;
    d.mipLevelCount = uint32_t(mipLevelCount);
    d.sampleCount = uint32_t(samples);
    tex = rhiD->dev.CreateTexture(&d);
    viewDim = cube ? wgpu::TextureViewDimension::Cube : is3D ? wgpu::TextureViewDimension::e3D
            : array ? wgpu::TextureViewDimension::e2DArray : wgpu::TextureViewDimension::e2D;
    wgpu::TextureViewDescriptor vd;
    vd.dimension = viewDim;
    if (isDepth(wformat))
        vd.aspect = wgpu::TextureAspect::DepthOnly;
    view = tex.CreateView(&vd);
    const bool f32 = m_format == RGBA32F || m_format == R32F;
    sampleType = isDepth(wformat) || samples > 1 || (f32 && !rhiD->filterable32F) ? wgpu::TextureSampleType::UnfilterableFloat
                                                                                : wgpu::TextureSampleType::Float;
    ++generation;
    rhiD->registerResource(this);
    return bool(tex);
}

void QWebGPUSampler::destroy()
{
    if (!sampler)
        return;
    sampler = nullptr;
    QRHI_RES_RHI(QRhiWebGPU);
    if (rhiD)
        rhiD->unregisterResource(this);
}

bool QWebGPUSampler::create()
{
    destroy();
    QRHI_RES_RHI(QRhiWebGPU);
    const auto address = [](AddressMode m) {
        return m == Repeat ? wgpu::AddressMode::Repeat : m == Mirror ? wgpu::AddressMode::MirrorRepeat : wgpu::AddressMode::ClampToEdge;
    };
    const auto filter = [](Filter f) { return f == Linear ? wgpu::FilterMode::Linear : wgpu::FilterMode::Nearest; };
    wgpu::SamplerDescriptor d;
    d.addressModeU = address(m_addressU);
    d.addressModeV = address(m_addressV);
    d.addressModeW = address(m_addressW);
    d.magFilter = filter(m_magFilter);
    d.minFilter = filter(m_minFilter);
    d.mipmapFilter = m_mipmapMode == Linear ? wgpu::MipmapFilterMode::Linear : wgpu::MipmapFilterMode::Nearest;
    d.lodMaxClamp = m_mipmapMode == None ? 0.f : 32.f;
    if (m_compareOp != Never)
        d.compare = toCompare(QRhiGraphicsPipeline::CompareOp(int(m_compareOp)));
    sampler = rhiD->dev.CreateSampler(&d);
    ++generation;
    rhiD->registerResource(this);
    return bool(sampler);
}

void QWebGPURenderPassDescriptor::destroy()
{
    QRHI_RES_RHI(QRhiWebGPU);
    if (rhiD)
        rhiD->unregisterResource(this);
}

bool QWebGPURenderPassDescriptor::isCompatible(const QRhiRenderPassDescriptor *other) const
{
    return other && serializedFormat() == other->serializedFormat();
}

QRhiRenderPassDescriptor *QWebGPURenderPassDescriptor::newCompatibleRenderPassDescriptor() const
{
    auto *rp = new QWebGPURenderPassDescriptor(m_rhi);
    rp->colorFormats = colorFormats;
    rp->dsFormat = dsFormat;
    QRHI_RES_RHI(QRhiWebGPU);
    rhiD->registerResource(rp, false);
    return rp;
}

QVector<quint32> QWebGPURenderPassDescriptor::serializedFormat() const
{
    QVector<quint32> v;
    for (auto f : colorFormats)
        v.append(quint32(f));
    v.append(quint32(dsFormat));
    return v;
}

void QWebGPUTextureRenderTarget::destroy()
{
    if (d.colors.isEmpty() && !d.ds)
        return;
    d.colors.clear();
    d.ds = nullptr;
    QRHI_RES_RHI(QRhiWebGPU);
    if (rhiD)
        rhiD->unregisterResource(this);
}

QSize QWebGPUTextureRenderTarget::pixelSize() const
{
    if (!QRhiRenderTargetAttachmentTracker::isUpToDate<QWebGPUTexture, QWebGPURenderBuffer>(m_desc, d.currentResIdList))
        const_cast<QWebGPUTextureRenderTarget *>(this)->create();
    return d.pixelSize;
}

QRhiRenderPassDescriptor *QWebGPUTextureRenderTarget::newCompatibleRenderPassDescriptor()
{
    auto *rp = new QWebGPURenderPassDescriptor(m_rhi);
    for (auto it = m_desc.cbeginColorAttachments(); it != m_desc.cendColorAttachments(); ++it) {
        if (it->texture())
            rp->colorFormats.append(toFormat(it->texture()->format(), it->texture()->flags().testFlag(QRhiTexture::sRGB)));
        else if (it->renderBuffer())
            rp->colorFormats.append(toFormat(it->renderBuffer()->backingFormat(), false));
    }
    if (m_desc.depthTexture())
        rp->dsFormat = toFormat(m_desc.depthTexture()->format(), false);
    else if (m_desc.depthStencilBuffer())
        rp->dsFormat = wgpu::TextureFormat::Depth24PlusStencil8;
    QRHI_RES_RHI(QRhiWebGPU);
    rhiD->registerResource(rp, false);
    return rp;
}

bool QWebGPUTextureRenderTarget::create()
{
    destroy();
    QRHI_RES_RHI(QRhiWebGPU);
    d.rp = QRHI_RES(QWebGPURenderPassDescriptor, m_renderPassDesc);
    d.dsTex = nullptr;
    const auto viewOf = [](QWebGPUTexture *t, int layer, int level) {
        wgpu::TextureViewDescriptor vd;
        vd.dimension = wgpu::TextureViewDimension::e2D;
        vd.baseMipLevel = uint32_t(level);
        vd.mipLevelCount = 1;
        vd.baseArrayLayer = uint32_t(layer);
        vd.arrayLayerCount = 1;
        return t->tex.CreateView(&vd);
    };
    for (auto it = m_desc.cbeginColorAttachments(); it != m_desc.cendColorAttachments(); ++it) {
        QWebGPURenderTargetData::Color c;
        if (auto *t = QRHI_RES(QWebGPUTexture, it->texture())) {
            c.view = viewOf(t, it->layer(), it->level());
            c.tex = t;
            if (d.colors.isEmpty()) {
                d.pixelSize = rhiD->q->sizeForMipLevel(it->level(), t->pixelSize());
                d.sampleCount = t->samples;
            }
        } else if (auto *rb = QRHI_RES(QWebGPURenderBuffer, it->renderBuffer())) {
            c.view = rb->view;
            if (d.colors.isEmpty()) {
                d.pixelSize = rb->pixelSize();
                d.sampleCount = rb->samples;
            }
        }
        if (auto *t = QRHI_RES(QWebGPUTexture, it->resolveTexture())) {
            c.resolve = viewOf(t, it->resolveLayer(), it->resolveLevel());
            c.resolveTex = t;
        }
        d.colors.append(c);
    }
    if (auto *t = QRHI_RES(QWebGPUTexture, m_desc.depthTexture())) {
        d.ds = viewOf(t, 0, 0);
        d.dsTex = t;
        if (d.colors.isEmpty()) {
            d.pixelSize = t->pixelSize();
            d.sampleCount = t->samples;
        }
    } else if (auto *rb = QRHI_RES(QWebGPURenderBuffer, m_desc.depthStencilBuffer())) {
        d.ds = rb->view;
        if (d.colors.isEmpty()) {
            d.pixelSize = rb->pixelSize();
            d.sampleCount = rb->samples;
        }
    }
    d.preserveColor = m_flags.testFlag(PreserveColorContents);
    d.preserveDs = m_flags.testFlag(PreserveDepthStencilContents);
    QRhiRenderTargetAttachmentTracker::updateResIdList<QWebGPUTexture, QWebGPURenderBuffer>(m_desc, &d.currentResIdList);
    rhiD->registerResource(this);
    return true;
}

void QWebGPUShaderResourceBindings::destroy()
{
    sorted.clear();
    bound.clear();
    dynamicBindings.clear();
    groups[0] = groups[1] = nullptr;
    layouts = {};
    QRHI_RES_RHI(QRhiWebGPU);
    if (rhiD)
        rhiD->unregisterResource(this);
}

bool QWebGPUShaderResourceBindings::create()
{
    destroy();
    QRHI_RES_RHI(QRhiWebGPU);
    if (!rhiD->sanityCheckShaderResourceBindings(this))
        return false;
    rhiD->updateLayoutDesc(this);
    std::copy(m_bindings.cbegin(), m_bindings.cend(), std::back_inserter(sorted));
    std::sort(sorted.begin(), sorted.end(), QRhiImplementation::sortedBindingLessThan);

    QVarLengthArray<wgpu::BindGroupLayoutEntry, 16> entries[2];
    QByteArray key;
    const auto add = [&](int group, const wgpu::BindGroupLayoutEntry &e, std::initializer_list<quint32> parts) {
        entries[group].append(e);
        key.append(char(group));
        for (quint32 p : { e.binding, quint32(e.visibility) })
            key.append(reinterpret_cast<const char *>(&p), 4);
        for (quint32 p : parts)
            key.append(reinterpret_cast<const char *>(&p), 4);
    };
    for (const auto &b : std::as_const(sorted)) {
        const auto *d = QRhiImplementation::shaderResourceBindingData(b);
        wgpu::BindGroupLayoutEntry e;
        e.binding = uint32_t(d->binding);
        e.visibility = toStages(d->stage);
        switch (d->type) {
        case QRhiShaderResourceBinding::UniformBuffer:
            e.buffer.type = wgpu::BufferBindingType::Uniform;
            e.buffer.hasDynamicOffset = d->u.ubuf.hasDynamicOffset;
            if (d->u.ubuf.hasDynamicOffset)
                dynamicBindings.append(d->binding);
            add(0, e, { 1, d->u.ubuf.hasDynamicOffset });
            break;
        case QRhiShaderResourceBinding::SampledTexture:
        case QRhiShaderResourceBinding::Texture:
        case QRhiShaderResourceBinding::Sampler: {
            if (d->u.stex.count != 1) {
                qWarning("WebGPU: arrays of textures are not supported");
                return false;
            }
            auto *t = QRHI_RES(QWebGPUTexture, d->u.stex.texSamplers[0].tex);
            auto *s = QRHI_RES(QWebGPUSampler, d->u.stex.texSamplers[0].sampler);
            const bool filterable = !t || t->sampleType == wgpu::TextureSampleType::Float;
            if (d->type != QRhiShaderResourceBinding::Sampler) {
                e.texture.sampleType = t ? t->sampleType : wgpu::TextureSampleType::Float;
                e.texture.viewDimension = t ? t->viewDim : wgpu::TextureViewDimension::e2D;
                e.texture.multisampled = t && t->samples > 1;
                add(0, e, { 2, quint32(e.texture.sampleType), quint32(e.texture.viewDimension), quint32(bool(e.texture.multisampled)) });
            }
            if (d->type != QRhiShaderResourceBinding::Texture) {
                e.texture = {};
                e.texture.sampleType = wgpu::TextureSampleType::BindingNotUsed;
                e.sampler.type = s && s->textureCompareOp() != QRhiSampler::Never ? wgpu::SamplerBindingType::Comparison
                        : filterable ? wgpu::SamplerBindingType::Filtering : wgpu::SamplerBindingType::NonFiltering;
                add(1, e, { 3, quint32(e.sampler.type) });
            }
            break;
        }
        default:
            qWarning("WebGPU: unsupported shader resource type %d", int(d->type));
            return false;
        }
    }
    layouts = rhiD->layoutsFor(key, entries);
    ++generation;
    rhiD->registerResource(this, false);
    return true;
}

void QWebGPUShaderResourceBindings::updateResources(UpdateFlags)
{
    create();
}

bool QWebGPUShaderResourceBindings::sync()
{
    QVarLengthArray<std::pair<quint64, uint>, 16> now;
    for (const auto &b : std::as_const(sorted)) {
        const auto *d = QRhiImplementation::shaderResourceBindingData(b);
        if (d->type == QRhiShaderResourceBinding::UniformBuffer) {
            auto *buf = QRHI_RES(QWebGPUBuffer, d->u.ubuf.buf);
            now.append({ buf->globalResourceId(), buf->generation });
        } else {
            if (auto *t = QRHI_RES(QWebGPUTexture, d->u.stex.texSamplers[0].tex))
                now.append({ t->globalResourceId(), t->generation });
            if (auto *s = QRHI_RES(QWebGPUSampler, d->u.stex.texSamplers[0].sampler))
                now.append({ s->globalResourceId(), s->generation });
        }
    }
    if (groups[0] && now == bound)
        return true;
    QRHI_RES_RHI(QRhiWebGPU);
    QVarLengthArray<wgpu::BindGroupEntry, 16> entries[2];
    for (const auto &b : std::as_const(sorted)) {
        const auto *d = QRhiImplementation::shaderResourceBindingData(b);
        wgpu::BindGroupEntry e;
        e.binding = uint32_t(d->binding);
        if (d->type == QRhiShaderResourceBinding::UniformBuffer) {
            auto *buf = QRHI_RES(QWebGPUBuffer, d->u.ubuf.buf);
            const quint64 whole = buf->buf.GetSize() - d->u.ubuf.offset;
            e.buffer = buf->buf;
            e.offset = d->u.ubuf.offset;
            // WGSL rounds a uniform block's size up to 16.
            e.size = d->u.ubuf.maybeSize ? qMin<quint64>(alignUp<quint32>(d->u.ubuf.maybeSize, 16), whole) : qMin<quint64>(whole, 65536);
            entries[0].append(e);
            continue;
        }
        if (auto *t = QRHI_RES(QWebGPUTexture, d->u.stex.texSamplers[0].tex)) {
            e.textureView = t->view;
            entries[0].append(e);
            e.textureView = nullptr;
        }
        if (auto *s = QRHI_RES(QWebGPUSampler, d->u.stex.texSamplers[0].sampler)) {
            e.sampler = s->sampler;
            entries[1].append(e);
        }
    }
    for (int g = 0; g < 2; ++g) {
        wgpu::BindGroupDescriptor d;
        d.layout = layouts.groups[g];
        d.entryCount = size_t(entries[g].size());
        d.entries = entries[g].constData();
        groups[g] = rhiD->dev.CreateBindGroup(&d);
    }
    bound = now;
    return true;
}

void QWebGPUGraphicsPipeline::destroy()
{
    if (!ps[0])
        return;
    for (auto &p : ps)
        p = nullptr;
    QRHI_RES_RHI(QRhiWebGPU);
    if (rhiD)
        rhiD->unregisterResource(this);
}

bool QWebGPUGraphicsPipeline::create()
{
    destroy();
    QRHI_RES_RHI(QRhiWebGPU);
    rhiD->pipelineCreationStart();
    if (!rhiD->sanityCheckGraphicsPipeline(this))
        return false;
    wgpu::RenderPipelineDescriptor d;
    wgpu::FragmentState fs;
    for (const QRhiShaderStage &stage : std::as_const(m_shaderStages)) {
        const wgpu::ShaderModule m = rhiD->shaderModule(stage);
        if (!m)
            return false;
        if (stage.type() == QRhiShaderStage::Vertex) {
            d.vertex.module = m;
            d.vertex.entryPoint = "main";
        } else if (stage.type() == QRhiShaderStage::Fragment) {
            fs.module = m;
            fs.entryPoint = "main";
            d.fragment = &fs;
        } else {
            qWarning("WebGPU: unsupported shader stage %d", int(stage.type()));
            return false;
        }
    }

    const int bindingCount = int(m_vertexInputLayout.cendBindings() - m_vertexInputLayout.cbeginBindings());
    QVarLengthArray<QVarLengthArray<wgpu::VertexAttribute, 8>, 4> attributes(bindingCount);
    for (auto it = m_vertexInputLayout.cbeginAttributes(); it != m_vertexInputLayout.cendAttributes(); ++it) {
        wgpu::VertexAttribute a;
        a.format = toVertexFormat(it->format());
        a.offset = it->offset();
        a.shaderLocation = uint32_t(it->location());
        attributes[it->binding()].append(a);
    }
    QVarLengthArray<wgpu::VertexBufferLayout, 4> buffers;
    for (int i = 0; i < bindingCount; ++i) {
        const auto *b = m_vertexInputLayout.cbeginBindings() + i;
        wgpu::VertexBufferLayout l;
        l.arrayStride = b->stride();
        l.stepMode = b->classification() == QRhiVertexInputBinding::PerInstance ? wgpu::VertexStepMode::Instance : wgpu::VertexStepMode::Vertex;
        l.attributeCount = size_t(attributes[i].size());
        l.attributes = attributes[i].constData();
        buffers.append(l);
    }
    d.vertex.bufferCount = size_t(buffers.size());
    d.vertex.buffers = buffers.constData();

    const auto *rp = QRHI_RES(QWebGPURenderPassDescriptor, m_renderPassDesc);
    QVarLengthArray<wgpu::ColorTargetState, 8> targets;
    QVarLengthArray<wgpu::BlendState, 8> blends(rp->colorFormats.size());
    for (int i = 0; i < rp->colorFormats.size(); ++i) {
        const TargetBlend tb = i < m_targetBlends.size() ? m_targetBlends[i] : TargetBlend();
        wgpu::ColorTargetState t;
        t.format = rp->colorFormats[i];
        t.writeMask = wgpu::ColorWriteMask::None;
        if (tb.colorWrite.testFlag(R)) t.writeMask |= wgpu::ColorWriteMask::Red;
        if (tb.colorWrite.testFlag(G)) t.writeMask |= wgpu::ColorWriteMask::Green;
        if (tb.colorWrite.testFlag(B)) t.writeMask |= wgpu::ColorWriteMask::Blue;
        if (tb.colorWrite.testFlag(A)) t.writeMask |= wgpu::ColorWriteMask::Alpha;
        if (tb.enable) {
            blends[i].color = toBlend(tb.srcColor, tb.dstColor, tb.opColor);
            blends[i].alpha = toBlend(tb.srcAlpha, tb.dstAlpha, tb.opAlpha);
            t.blend = &blends[i];
        }
        targets.append(t);
    }
    fs.targetCount = size_t(targets.size());
    fs.targets = targets.constData();

    switch (m_topology) {
    case Triangles: d.primitive.topology = wgpu::PrimitiveTopology::TriangleList; break;
    case TriangleStrip: d.primitive.topology = wgpu::PrimitiveTopology::TriangleStrip; break;
    case Lines: d.primitive.topology = wgpu::PrimitiveTopology::LineList; break;
    case LineStrip: d.primitive.topology = wgpu::PrimitiveTopology::LineStrip; break;
    case Points: d.primitive.topology = wgpu::PrimitiveTopology::PointList; break;
    default: qWarning("WebGPU: unsupported topology %d", int(m_topology)); return false;
    }
    strip = m_topology == TriangleStrip || m_topology == LineStrip;
    d.primitive.cullMode = m_cullMode == Front ? wgpu::CullMode::Front : m_cullMode == Back ? wgpu::CullMode::Back : wgpu::CullMode::None;
    d.primitive.frontFace = m_frontFace == CCW ? wgpu::FrontFace::CCW : wgpu::FrontFace::CW;

    wgpu::DepthStencilState ds;
    if (rp->dsFormat != wgpu::TextureFormat::Undefined) {
        ds.format = rp->dsFormat;
        ds.depthWriteEnabled = m_depthWrite;
        ds.depthCompare = m_depthTest ? toCompare(m_depthOp) : wgpu::CompareFunction::Always;
        if (hasStencil(rp->dsFormat) && m_stencilTest) {
            ds.stencilFront = toStencilFace(m_stencilFront);
            ds.stencilBack = toStencilFace(m_stencilBack);
            ds.stencilReadMask = m_stencilReadMask;
            ds.stencilWriteMask = m_stencilWriteMask;
        }
        if (d.primitive.topology == wgpu::PrimitiveTopology::TriangleList || d.primitive.topology == wgpu::PrimitiveTopology::TriangleStrip) {
            ds.depthBias = m_depthBias;
            ds.depthBiasSlopeScale = m_slopeScaledDepthBias;
        }
        d.depthStencil = &ds;
    }
    d.multisample.count = uint32_t(rhiD->effectiveSampleCount(m_sampleCount));
    d.layout = QRHI_RES(QWebGPUShaderResourceBindings, m_shaderResourceBindings)->layouts.pipeline;

    for (int i = 0; i < (strip ? 3 : 1); ++i) {
        d.primitive.stripIndexFormat = i == 1 ? wgpu::IndexFormat::Uint16 : i == 2 ? wgpu::IndexFormat::Uint32 : wgpu::IndexFormat::Undefined;
        ps[i] = rhiD->dev.CreateRenderPipeline(&d);
    }
    rhiD->pipelineCreationEnd();
    ++generation;
    rhiD->registerResource(this);
    return bool(ps[0]);
}

// ---- swapchain ------------------------------------------------------------------------------

void QWebGPUSwapChain::destroy()
{
    if (!surface)
        return;
    surface.Unconfigure();
    surface = nullptr;
    color = nullptr;
    msaa = nullptr;
    rt.d.colors.clear();
    rt.d.ds = nullptr;
    QRHI_RES_RHI(QRhiWebGPU);
    if (rhiD)
        rhiD->unregisterResource(this);
}

QSize QWebGPUSwapChain::surfacePixelSize()
{
    return m_window ? m_window->size() * m_window->devicePixelRatio() : QSize();
}

QRhiRenderPassDescriptor *QWebGPUSwapChain::newCompatibleRenderPassDescriptor()
{
    auto *rp = new QWebGPURenderPassDescriptor(m_rhi);
    rp->colorFormats.append(wgpu::TextureFormat::BGRA8Unorm);
    if (m_depthStencil)
        rp->dsFormat = wgpu::TextureFormat::Depth24PlusStencil8;
    QRHI_RES_RHI(QRhiWebGPU);
    rhiD->registerResource(rp, false);
    return rp;
}

bool QWebGPUSwapChain::createOrResize()
{
    QRHI_RES_RHI(QRhiWebGPU);
    m_currentPixelSize = surfacePixelSize();
    if (m_currentPixelSize.isEmpty())
        return false;
    if (!surface) {
        // QWasmWindow registers its canvas under this name (specialHTMLTargets).
        const std::string selector = "!qtwindow" + std::to_string(m_window->winId());
        wgpu::EmscriptenSurfaceSourceCanvasHTMLSelector src;
        src.selector = selector.c_str();
        wgpu::SurfaceDescriptor sd;
        sd.nextInChain = &src;
        surface = wgpu::CreateInstance().CreateSurface(&sd);
        rhiD->registerResource(this);
    }
    if (!surface) {
        qWarning("WebGPU: no surface for the window");
        return false;
    }
    wgpu::SurfaceConfiguration c;
    c.device = rhiD->dev;
    c.format = wgpu::TextureFormat::BGRA8Unorm;
    c.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::CopyDst;
    c.width = uint32_t(m_currentPixelSize.width());
    c.height = uint32_t(m_currentPixelSize.height());
    c.alphaMode = m_flags.testFlag(SurfaceHasPreMulAlpha) ? wgpu::CompositeAlphaMode::Premultiplied : wgpu::CompositeAlphaMode::Opaque;
    surface.Configure(&c);

    const int samples = rhiD->effectiveSampleCount(m_sampleCount);
    color = attachment(rhiD->dev, c.format, m_currentPixelSize, 1, wgpu::TextureUsage::CopySrc);
    msaa = samples > 1 ? attachment(rhiD->dev, c.format, m_currentPixelSize, samples) : nullptr;
    if (m_depthStencil && m_depthStencil->pixelSize() != m_currentPixelSize) {
        if (m_depthStencil->flags().testFlag(QRhiRenderBuffer::UsedWithSwapChainOnly)) {
            m_depthStencil->setPixelSize(m_currentPixelSize);
            if (!m_depthStencil->create())
                qWarning("WebGPU: no depth-stencil buffer for the window");
        }
    }
    rt.setRenderPassDescriptor(m_renderPassDesc);
    rt.d.rp = QRHI_RES(QWebGPURenderPassDescriptor, m_renderPassDesc);
    rt.d.pixelSize = m_currentPixelSize;
    rt.d.dpr = float(m_window->devicePixelRatio());
    rt.d.sampleCount = samples;
    rt.d.colors.clear();
    QWebGPURenderTargetData::Color att;
    att.view = msaa ? msaa.CreateView() : color.CreateView();
    if (msaa)
        att.resolve = color.CreateView();
    rt.d.colors.append(att);
    rt.d.ds = m_depthStencil ? QRHI_RES(QWebGPURenderBuffer, m_depthStencil)->view : nullptr;
    frameCount = 0;
    return true;
}

QRhiImplementation *qrhi_newWebGPU(QRhiWebGPUInitParams *params)
{
    return new QRhiWebGPU(params);
}

QT_END_NAMESPACE
