// Copyright (C) 2026 qtclient contributors
// SPDX-License-Identifier: LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#ifndef QRHIWEBGPU_P_H
#define QRHIWEBGPU_P_H

// QRhi on WebGPU (webgpu.h, Dawn's emdawnwebgpu in the browser).
//
// Shaders: WGSL from the QShader (QShader::WgslShader, version 100). Buffers and textures keep
// their QRhi binding in group 0; the sampler of a combined image sampler has the same binding in
// group 1.
//
// Queue writes run before the commands of a later submit, so a resource written after the open
// encoder used it submits that encoder first (submitIfUsed).

#include "qrhi_p.h"
#include <webgpu/webgpu_cpp.h>

QT_BEGIN_NAMESPACE

class QRhiWebGPU;

struct QWebGPUBuffer : public QRhiBuffer
{
    friend class QRhiWebGPU;
    QWebGPUBuffer(QRhiImplementation *rhi, Type type, UsageFlags usage, quint32 size)
        : QRhiBuffer(rhi, type, usage, size) {}
    ~QWebGPUBuffer() { destroy(); }
    void destroy() override;
    bool create() override;
    char *beginFullDynamicBufferUpdateForCurrentFrame() override;
    void endFullDynamicBufferUpdateForCurrentFrame() override;
    void write(quint32 offset, const char *src, quint32 size);

    wgpu::Buffer buf;
    QByteArray shadow; // writes must start and end on 4 bytes: the rest comes from here
    uint generation = 0;
    quint64 usedIn = 0;
};

struct QWebGPURenderBuffer : public QRhiRenderBuffer
{
    friend class QRhiWebGPU;
    QWebGPURenderBuffer(QRhiImplementation *rhi, Type type, const QSize &pixelSize, int sampleCount,
                        Flags flags, QRhiTexture::Format backingFormatHint)
        : QRhiRenderBuffer(rhi, type, pixelSize, sampleCount, flags, backingFormatHint) {}
    ~QWebGPURenderBuffer() { destroy(); }
    void destroy() override;
    bool create() override;
    QRhiTexture::Format backingFormat() const override;

    wgpu::Texture tex;
    wgpu::TextureView view;
    wgpu::TextureFormat format = wgpu::TextureFormat::Undefined;
    int samples = 1;
    uint generation = 0;
};

struct QWebGPUTexture : public QRhiTexture
{
    friend class QRhiWebGPU;
    QWebGPUTexture(QRhiImplementation *rhi, Format format, const QSize &pixelSize, int depth,
                   int arraySize, int sampleCount, Flags flags)
        : QRhiTexture(rhi, format, pixelSize, depth, arraySize, sampleCount, flags) {}
    ~QWebGPUTexture() { destroy(); }
    void destroy() override;
    bool create() override;

    wgpu::Texture tex;
    wgpu::TextureView view;
    wgpu::TextureFormat wformat = wgpu::TextureFormat::Undefined;
    wgpu::TextureViewDimension viewDim = wgpu::TextureViewDimension::e2D;
    wgpu::TextureSampleType sampleType = wgpu::TextureSampleType::Float;
    int mipLevelCount = 1;
    int samples = 1;
    uint generation = 0;
    quint64 usedIn = 0;
};

struct QWebGPUSampler : public QRhiSampler
{
    friend class QRhiWebGPU;
    QWebGPUSampler(QRhiImplementation *rhi, Filter magFilter, Filter minFilter, Filter mipmapMode,
                   AddressMode u, AddressMode v, AddressMode w)
        : QRhiSampler(rhi, magFilter, minFilter, mipmapMode, u, v, w) {}
    ~QWebGPUSampler() { destroy(); }
    void destroy() override;
    bool create() override;

    wgpu::Sampler sampler;
    uint generation = 0;
};

struct QWebGPURenderPassDescriptor : public QRhiRenderPassDescriptor
{
    friend class QRhiWebGPU;
    QWebGPURenderPassDescriptor(QRhiImplementation *rhi) : QRhiRenderPassDescriptor(rhi) {}
    ~QWebGPURenderPassDescriptor() { destroy(); }
    void destroy() override;
    bool isCompatible(const QRhiRenderPassDescriptor *other) const override;
    QRhiRenderPassDescriptor *newCompatibleRenderPassDescriptor() const override;
    QVector<quint32> serializedFormat() const override;

    QVarLengthArray<wgpu::TextureFormat, 8> colorFormats;
    wgpu::TextureFormat dsFormat = wgpu::TextureFormat::Undefined;
};

struct QWebGPURenderTargetData
{
    struct Color {
        wgpu::TextureView view;
        wgpu::TextureView resolve;
        QWebGPUTexture *tex = nullptr;
        QWebGPUTexture *resolveTex = nullptr;
    };
    QWebGPURenderPassDescriptor *rp = nullptr;
    QSize pixelSize;
    float dpr = 1;
    int sampleCount = 1;
    QVarLengthArray<Color, 8> colors;
    wgpu::TextureView ds;
    QWebGPUTexture *dsTex = nullptr;
    bool preserveColor = false;
    bool preserveDs = false;
    QRhiRenderTargetAttachmentTracker::ResIdList currentResIdList;
};

struct QWebGPUSwapChainRenderTarget : public QRhiSwapChainRenderTarget
{
    friend class QRhiWebGPU;
    QWebGPUSwapChainRenderTarget(QRhiImplementation *rhi, QRhiSwapChain *swapchain)
        : QRhiSwapChainRenderTarget(rhi, swapchain) {}
    ~QWebGPUSwapChainRenderTarget() { destroy(); }
    void destroy() override {}
    QSize pixelSize() const override { return d.pixelSize; }
    float devicePixelRatio() const override { return d.dpr; }
    int sampleCount() const override { return d.sampleCount; }

    QWebGPURenderTargetData d;
};

struct QWebGPUTextureRenderTarget : public QRhiTextureRenderTarget
{
    friend class QRhiWebGPU;
    QWebGPUTextureRenderTarget(QRhiImplementation *rhi, const QRhiTextureRenderTargetDescription &desc, Flags flags)
        : QRhiTextureRenderTarget(rhi, desc, flags) {}
    ~QWebGPUTextureRenderTarget() { destroy(); }
    void destroy() override;
    QSize pixelSize() const override;
    float devicePixelRatio() const override { return d.dpr; }
    int sampleCount() const override { return d.sampleCount; }
    QRhiRenderPassDescriptor *newCompatibleRenderPassDescriptor() override;
    bool create() override;

    QWebGPURenderTargetData d;
};

struct QWebGPULayouts
{
    wgpu::BindGroupLayout groups[2];
    wgpu::PipelineLayout pipeline;
};

struct QWebGPUShaderResourceBindings : public QRhiShaderResourceBindings
{
    friend class QRhiWebGPU;
    QWebGPUShaderResourceBindings(QRhiImplementation *rhi) : QRhiShaderResourceBindings(rhi) {}
    ~QWebGPUShaderResourceBindings() { destroy(); }
    void destroy() override;
    bool create() override;
    void updateResources(UpdateFlags flags) override;
    bool sync(); // (re)builds the bind groups when a bound resource was recreated

    QVarLengthArray<QRhiShaderResourceBinding, 8> sorted;
    QWebGPULayouts layouts;
    wgpu::BindGroup groups[2];
    QVarLengthArray<std::pair<quint64, uint>, 16> bound;
    QVarLengthArray<int, 4> dynamicBindings;
    uint generation = 0;
};

struct QWebGPUGraphicsPipeline : public QRhiGraphicsPipeline
{
    friend class QRhiWebGPU;
    QWebGPUGraphicsPipeline(QRhiImplementation *rhi) : QRhiGraphicsPipeline(rhi) {}
    ~QWebGPUGraphicsPipeline() { destroy(); }
    void destroy() override;
    bool create() override;

    wgpu::RenderPipeline ps[3]; // strips name their index format: none, 16 bit, 32 bit
    bool strip = false;
    uint generation = 0;
};

struct QWebGPUCommandBuffer : public QRhiCommandBuffer
{
    friend class QRhiWebGPU;
    QWebGPUCommandBuffer(QRhiImplementation *rhi) : QRhiCommandBuffer(rhi) {}
    ~QWebGPUCommandBuffer() { destroy(); }
    void destroy() override {}

    wgpu::RenderPassEncoder pass;
    QWebGPURenderTargetData *target = nullptr;
    QWebGPUGraphicsPipeline *pipeline = nullptr;
    int variant = -1;
    bool scissored = false;
    QRhiCommandBuffer::IndexFormat indexFormat = QRhiCommandBuffer::IndexUInt16;
};

struct QWebGPUSwapChain : public QRhiSwapChain
{
    friend class QRhiWebGPU;
    QWebGPUSwapChain(QRhiImplementation *rhi) : QRhiSwapChain(rhi), rt(rhi, this), cb(rhi) {}
    ~QWebGPUSwapChain() { destroy(); }
    void destroy() override;
    QRhiCommandBuffer *currentFrameCommandBuffer() override { return &cb; }
    QRhiRenderTarget *currentFrameRenderTarget() override { return &rt; }
    QSize surfacePixelSize() override;
    bool isFormatSupported(Format f) override { return f == SDR; }
    QRhiRenderPassDescriptor *newCompatibleRenderPassDescriptor() override;
    bool createOrResize() override;

    // Drawn into a texture of its own and copied to the canvas at the frame's end: the canvas's
    // texture is gone once the browser gets control, and a frame may suspend (JSPI).
    wgpu::Surface surface;
    wgpu::Texture color;
    wgpu::Texture msaa;
    QWebGPUSwapChainRenderTarget rt;
    QWebGPUCommandBuffer cb;
    int frameCount = 0;
};

class QRhiWebGPU : public QRhiImplementation
{
public:
    explicit QRhiWebGPU(QRhiWebGPUInitParams *params);

    bool create(QRhi::Flags flags) override;
    void destroy() override;

    QRhiGraphicsPipeline *createGraphicsPipeline() override { return new QWebGPUGraphicsPipeline(this); }
    QRhiComputePipeline *createComputePipeline() override { return nullptr; }
    QRhiShaderResourceBindings *createShaderResourceBindings() override { return new QWebGPUShaderResourceBindings(this); }
    QRhiBuffer *createBuffer(QRhiBuffer::Type type, QRhiBuffer::UsageFlags usage, quint32 size) override
    { return new QWebGPUBuffer(this, type, usage, size); }
    QRhiRenderBuffer *createRenderBuffer(QRhiRenderBuffer::Type type, const QSize &pixelSize, int sampleCount,
                                         QRhiRenderBuffer::Flags flags, QRhiTexture::Format hint) override
    { return new QWebGPURenderBuffer(this, type, pixelSize, sampleCount, flags, hint); }
    QRhiTexture *createTexture(QRhiTexture::Format format, const QSize &pixelSize, int depth, int arraySize,
                               int sampleCount, QRhiTexture::Flags flags) override
    { return new QWebGPUTexture(this, format, pixelSize, depth, arraySize, sampleCount, flags); }
    QRhiSampler *createSampler(QRhiSampler::Filter magFilter, QRhiSampler::Filter minFilter, QRhiSampler::Filter mipmapMode,
                               QRhiSampler::AddressMode u, QRhiSampler::AddressMode v, QRhiSampler::AddressMode w) override
    { return new QWebGPUSampler(this, magFilter, minFilter, mipmapMode, u, v, w); }
    QRhiTextureRenderTarget *createTextureRenderTarget(const QRhiTextureRenderTargetDescription &desc,
                                                       QRhiTextureRenderTarget::Flags flags) override
    { return new QWebGPUTextureRenderTarget(this, desc, flags); }
    QRhiShadingRateMap *createShadingRateMap() override { return nullptr; }
    QRhiSwapChain *createSwapChain() override { return new QWebGPUSwapChain(this); }

    QRhi::FrameOpResult beginFrame(QRhiSwapChain *swapChain, QRhi::BeginFrameFlags flags) override;
    QRhi::FrameOpResult endFrame(QRhiSwapChain *swapChain, QRhi::EndFrameFlags flags) override;
    QRhi::FrameOpResult beginOffscreenFrame(QRhiCommandBuffer **cb, QRhi::BeginFrameFlags flags) override;
    QRhi::FrameOpResult endOffscreenFrame(QRhi::EndFrameFlags flags) override;
    QRhi::FrameOpResult finish() override;

    void resourceUpdate(QRhiCommandBuffer *cb, QRhiResourceUpdateBatch *resourceUpdates) override;
    void beginPass(QRhiCommandBuffer *cb, QRhiRenderTarget *rt, const QColor &colorClearValue,
                   const QRhiDepthStencilClearValue &depthStencilClearValue,
                   QRhiResourceUpdateBatch *resourceUpdates, QRhiCommandBuffer::BeginPassFlags flags) override;
    void endPass(QRhiCommandBuffer *cb, QRhiResourceUpdateBatch *resourceUpdates) override;
    void setGraphicsPipeline(QRhiCommandBuffer *cb, QRhiGraphicsPipeline *ps) override;
    void setShaderResources(QRhiCommandBuffer *cb, QRhiShaderResourceBindings *srb, int dynamicOffsetCount,
                            const QRhiCommandBuffer::DynamicOffset *dynamicOffsets) override;
    void setVertexInput(QRhiCommandBuffer *cb, int startBinding, int bindingCount,
                        const QRhiCommandBuffer::VertexInput *bindings, QRhiBuffer *indexBuf, quint32 indexOffset,
                        QRhiCommandBuffer::IndexFormat indexFormat) override;
    void setViewport(QRhiCommandBuffer *cb, const QRhiViewport &viewport) override;
    void setScissor(QRhiCommandBuffer *cb, const QRhiScissor &scissor) override;
    void setBlendConstants(QRhiCommandBuffer *cb, const QColor &c) override;
    void setStencilRef(QRhiCommandBuffer *cb, quint32 refValue) override;
    void setShadingRate(QRhiCommandBuffer *, const QSize &) override {}
    void draw(QRhiCommandBuffer *cb, quint32 vertexCount, quint32 instanceCount, quint32 firstVertex,
              quint32 firstInstance) override;
    void drawIndexed(QRhiCommandBuffer *cb, quint32 indexCount, quint32 instanceCount, quint32 firstIndex,
                     qint32 vertexOffset, quint32 firstInstance) override;
    void debugMarkBegin(QRhiCommandBuffer *, const QByteArray &) override {}
    void debugMarkEnd(QRhiCommandBuffer *) override {}
    void debugMarkMsg(QRhiCommandBuffer *, const QByteArray &) override {}
    void beginComputePass(QRhiCommandBuffer *cb, QRhiResourceUpdateBatch *u, QRhiCommandBuffer::BeginPassFlags) override
    { if (u) resourceUpdate(cb, u); }
    void endComputePass(QRhiCommandBuffer *cb, QRhiResourceUpdateBatch *u) override { if (u) resourceUpdate(cb, u); }
    void setComputePipeline(QRhiCommandBuffer *, QRhiComputePipeline *) override {}
    void dispatch(QRhiCommandBuffer *, int, int, int) override {}
    const QRhiNativeHandles *nativeHandles(QRhiCommandBuffer *) override { return nullptr; }
    void beginExternal(QRhiCommandBuffer *) override {}
    void endExternal(QRhiCommandBuffer *) override {}
    double lastCompletedGpuTime(QRhiCommandBuffer *) override { return 0; }

    QList<int> supportedSampleCounts() const override { return { 1, 4 }; }
    QList<QSize> supportedShadingRates(int) const override { return { QSize(1, 1) }; }
    int ubufAlignment() const override { return 256; }
    bool isYUpInFramebuffer() const override { return false; }
    bool isYUpInNDC() const override { return true; }
    bool isClipDepthZeroToOne() const override { return true; }
    QMatrix4x4 clipSpaceCorrMatrix() const override;
    bool isTextureFormatSupported(QRhiTexture::Format format, QRhiTexture::Flags flags) const override;
    bool isFeatureSupported(QRhi::Feature feature) const override;
    int resourceLimit(QRhi::ResourceLimit limit) const override;
    const QRhiNativeHandles *nativeHandles() override { return &nativeHandlesStruct; }
    QRhiDriverInfo driverInfo() const override;
    QRhiStats statistics() override;
    bool makeThreadLocalNativeContextCurrent() override { return false; }
    void setQueueSubmitParams(QRhiNativeHandles *) override {}
    void releaseCachedResources() override;
    bool isDeviceLost() const override { return deviceLost; }
    QByteArray pipelineCacheData() override { return {}; }
    void setPipelineCacheData(const QByteArray &) override {}

    wgpu::CommandEncoder &encoder();
    void submit();
    // Inside a pass nothing can be submitted: the write then holds for the whole
    // frame, as with the dynamic buffers of the Vulkan and Metal backends.
    template<typename T> void submitIfUsed(T *res) { if (enc && !inPass && res->usedIn == serial) submit(); }
    template<typename T> void markUsed(T *res) { if (res) res->usedIn = serial; }
    void upload(QWebGPUTexture *tex, int layer, int level, const QRhiTextureSubresourceUploadDescription &desc);
    void generateMips(QWebGPUTexture *tex);
    void readTexture(const QRhiReadbackDescription &rb, QRhiReadbackResult *result);
    void startReadbacks();
    void prepareDraw(QWebGPUCommandBuffer *cb, bool indexed);
    wgpu::ShaderModule shaderModule(const QRhiShaderStage &stage);
    const QWebGPULayouts &layoutsFor(const QByteArray &key, const QVarLengthArray<wgpu::BindGroupLayoutEntry, 16> (&entries)[2]);

    struct Readback {
        wgpu::Buffer buf;
        quint32 srcBpl = 0;
        quint32 bpl = 0;
        int rows = 0;
        quint32 size = 0;
        QRhiReadbackResult *result = nullptr;
    };

    wgpu::Device dev;
    wgpu::Queue queue;
    wgpu::CommandEncoder enc;
    quint64 serial = 1;
    bool inPass = false;
    bool filterable32F = false;
    bool deviceLost = false;
    int mapsInFlight = 0;
    QList<Readback> readbacks;
    QHash<QByteArray, wgpu::ShaderModule> shaderCache;
    QHash<QByteArray, QWebGPULayouts> layoutCache;
    QHash<quint32, wgpu::RenderPipeline> mipPipelines;
    wgpu::ShaderModule mipShader;
    QWebGPUSwapChain *currentSwapChain = nullptr;
    QWebGPUCommandBuffer offscreenCb;
    QRhiWebGPUNativeHandles nativeHandlesStruct;
};

QT_END_NAMESPACE

#endif
