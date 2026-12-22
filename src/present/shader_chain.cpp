#include "present/shader_chain.h"

#include <cstring>
#include <exception>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "core/paths.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define LIBRA_RUNTIME_D3D11
#endif
#define LIBRA_RUNTIME_OPENGL
#include <librashader.h>

namespace offroad {

namespace {

// The calls used, looked up in the library by name; the library itself is never linked.
struct Lib {
    SDL_SharedObject* so = nullptr;
    std::string why;
    LIBRASHADER_API_VERSION api = 0;
    PFN_libra_preset_create preset_create = nullptr;
    PFN_libra_preset_free preset_free = nullptr;
    PFN_libra_error_write error_write = nullptr;
    PFN_libra_error_free_string error_free_string = nullptr;
    PFN_libra_error_free error_free = nullptr;
    PFN_libra_gl_filter_chain_create gl_create = nullptr;
    PFN_libra_gl_filter_chain_frame gl_frame = nullptr;
    PFN_libra_gl_filter_chain_free gl_free = nullptr;
#ifdef _WIN32
    PFN_libra_d3d11_filter_chain_create d3d11_create = nullptr;
    PFN_libra_d3d11_filter_chain_frame d3d11_frame = nullptr;
    PFN_libra_d3d11_filter_chain_free d3d11_free = nullptr;
#endif
};

Lib& lib() {
    static Lib l;
    static bool tried = false;
    if (tried) return l;
    tried = true;
#ifdef _WIN32
    const std::vector<std::string> names = {"librashader.dll"};
#elif defined(__APPLE__)
    const std::vector<std::string> names = {"librashader.dylib"};
#else
    const std::vector<std::string> names = {"librashader.so", "librashader.so.2"};
#endif
    // Next to the game first, then wherever the system looks.
    std::vector<std::string> tries;
    if (const char* base = SDL_GetBasePath())
        for (const auto& n : names) tries.push_back(std::string(base) + n);
    for (const auto& n : names) tries.push_back(n);
    for (const auto& t : tries)
        if ((l.so = SDL_LoadObject(t.c_str())) != nullptr) break;
    if (!l.so) {
        l.why = "no " + names[0] + " next to the game or on the system";
        return l;
    }
    bool ok = true;
    auto get = [&](auto& fn, const char* name) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(SDL_LoadFunction(l.so, name));
        ok = ok && fn != nullptr;
    };
    PFN_libra_instance_abi_version abi = nullptr;
    PFN_libra_instance_api_version api = nullptr;
    get(abi, "libra_instance_abi_version");
    get(api, "libra_instance_api_version");
    if (!ok || abi() != LIBRASHADER_CURRENT_ABI) {
        l.why = "this librashader is a version the game can't use (it needs ABI " +
                std::to_string(LIBRASHADER_CURRENT_ABI) + ")";
        SDL_UnloadObject(l.so);
        l.so = nullptr;
        return l;
    }
    l.api = api();
    get(l.preset_create, "libra_preset_create");
    get(l.preset_free, "libra_preset_free");
    get(l.error_write, "libra_error_write");
    get(l.error_free_string, "libra_error_free_string");
    get(l.error_free, "libra_error_free");
    get(l.gl_create, "libra_gl_filter_chain_create");
    get(l.gl_frame, "libra_gl_filter_chain_frame");
    get(l.gl_free, "libra_gl_filter_chain_free");
#ifdef _WIN32
    get(l.d3d11_create, "libra_d3d11_filter_chain_create");
    get(l.d3d11_frame, "libra_d3d11_filter_chain_frame");
    get(l.d3d11_free, "libra_d3d11_filter_chain_free");
#endif
    if (!ok) {
        l.why = "this librashader lacks calls the game needs";
        SDL_UnloadObject(l.so);
        l.so = nullptr;
    }
    return l;
}

// The options' version: the newest both sides know.
LIBRASHADER_API_VERSION api_version() {
    return lib().api < LIBRASHADER_CURRENT_VERSION ? lib().api : LIBRASHADER_API_VERSION(LIBRASHADER_CURRENT_VERSION);
}

std::string take_error(libra_error_t e) {
    std::string out = "unknown error";
    char* s = nullptr;
    if (lib().error_write(e, &s) == 0 && s) {
        out = s;
        lib().error_free_string(&s);
    }
    lib().error_free(&e);
    return out;
}

// ---- OpenGL: the calls needed to put SDL's state back after the chain draws ----------

#ifdef _WIN32
#define OR_GLAPI __stdcall
#else
#define OR_GLAPI
#endif
using GLenum = unsigned int;
using GLint = int;
using GLuint = unsigned int;
constexpr GLenum kGlDrawFbo = 0x8CA6, kGlReadFbo = 0x8CAA, kGlDrawFramebuffer = 0x8CA9,
                 kGlReadFramebuffer = 0x8CA8, kGlCurrentProgram = 0x8B8D, kGlVao = 0x85B5, kGlArrayBuffer = 0x8892,
                 kGlArrayBufferBinding = 0x8894, kGlUniformBuffer = 0x8A11, kGlPixelUnpackBuffer = 0x88EC,
                 kGlActiveTexture = 0x84E0, kGlTexture0 = 0x84C0, kGlFramebufferSrgb = 0x8DB9, kGlRgba8 = 0x8058,
                 kGlMajor = 0x821B, kGlMinor = 0x821C, kGlTexture2d = 0x0DE1,
                 kGlScissorTest = 0x0C11, kGlBlend = 0x0BE2, kGlTextureMaxLevel = 0x813D;
constexpr GLuint kGlUnits = 16;

const void* gl_loader(const char* name) {
    SDL_FunctionPointer f = SDL_GL_GetProcAddress(name);
    const void* p = nullptr;
    static_assert(sizeof f == sizeof p);
    std::memcpy(&p, &f, sizeof p);
    return p;
}

struct Gl {
    void(OR_GLAPI* GetIntegerv)(GLenum, GLint*) = nullptr;
    void(OR_GLAPI* BindFramebuffer)(GLenum, GLuint) = nullptr;
    void(OR_GLAPI* UseProgram)(GLuint) = nullptr;
    void(OR_GLAPI* BindVertexArray)(GLuint) = nullptr;
    void(OR_GLAPI* BindBuffer)(GLenum, GLuint) = nullptr;
    void(OR_GLAPI* ActiveTexture)(GLenum) = nullptr;
    void(OR_GLAPI* BindSampler)(GLuint, GLuint) = nullptr;
    void(OR_GLAPI* Disable)(GLenum) = nullptr;
    unsigned char(OR_GLAPI* IsEnabled)(GLenum) = nullptr;
    void(OR_GLAPI* BindTexture)(GLenum, GLuint) = nullptr;
    void(OR_GLAPI* TexParameteri)(GLenum, GLenum, GLint) = nullptr;
    bool load() {
        bool ok = true;
        auto get = [&](auto& fn, const char* name) {
            SDL_FunctionPointer f = SDL_GL_GetProcAddress(name);
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(f);
            ok = ok && f != nullptr;
        };
        get(GetIntegerv, "glGetIntegerv");
        get(BindFramebuffer, "glBindFramebuffer");
        get(UseProgram, "glUseProgram");
        get(BindVertexArray, "glBindVertexArray");
        get(BindBuffer, "glBindBuffer");
        get(ActiveTexture, "glActiveTexture");
        get(BindSampler, "glBindSampler");
        get(Disable, "glDisable");
        get(IsEnabled, "glIsEnabled");
        get(BindTexture, "glBindTexture");
        get(TexParameteri, "glTexParameteri");
        return ok;
    }
};

// What SDL's OpenGL renderer counts on staying put; the rest it sets again after a flush.
struct GlSaved {
    GLint draw_fbo = 0, read_fbo = 0, program = 0, vao = 0, array_buffer = 0, active = kGlTexture0;
    bool srgb = false;
    void save(const Gl& gl) {
        gl.GetIntegerv(kGlDrawFbo, &draw_fbo);
        gl.GetIntegerv(kGlReadFbo, &read_fbo);
        gl.GetIntegerv(kGlCurrentProgram, &program);
        gl.GetIntegerv(kGlVao, &vao);
        gl.GetIntegerv(kGlArrayBufferBinding, &array_buffer);
        gl.GetIntegerv(kGlActiveTexture, &active);
        srgb = gl.IsEnabled(kGlFramebufferSrgb) != 0;
        // SDL's clipping and blending are its own; it sets them again after the chain.
        gl.Disable(kGlScissorTest);
        gl.Disable(kGlBlend);
    }
    void restore(const Gl& gl) const {
        gl.BindFramebuffer(kGlDrawFramebuffer, GLuint(draw_fbo));
        gl.BindFramebuffer(kGlReadFramebuffer, GLuint(read_fbo));
        gl.UseProgram(GLuint(program));
        gl.BindVertexArray(GLuint(vao));
        gl.BindBuffer(kGlArrayBuffer, GLuint(array_buffer));
        gl.BindBuffer(kGlUniformBuffer, 0);
        gl.BindBuffer(kGlPixelUnpackBuffer, 0);  // or SDL's texture uploads would read from it
        for (GLuint i = 0; i < kGlUnits; ++i) gl.BindSampler(i, 0);  // samplers override SDL's filtering
        gl.ActiveTexture(GLenum(active));
        if (!srgb) gl.Disable(kGlFramebufferSrgb);
    }
};

#ifdef _WIN32
// Direct3D 11: SDL sets some state once (its input layout, vertex shader and its constants)
// and the rest after a flush. Everything the chain may change is kept and put back.
struct D3dSaved {
    ID3D11DeviceContext* c = nullptr;
    ID3D11InputLayout* layout = nullptr;
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11Buffer* vb = nullptr;
    UINT vb_stride = 0, vb_offset = 0;
    ID3D11Buffer* ib = nullptr;
    DXGI_FORMAT ib_format = DXGI_FORMAT_UNKNOWN;
    UINT ib_offset = 0;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11Buffer* vs_cb = nullptr;
    ID3D11Buffer* ps_cb = nullptr;
    ID3D11ShaderResourceView* srv[3] = {};
    ID3D11SamplerState* sampler[3] = {};
    ID3D11RasterizerState* rs = nullptr;
    ID3D11BlendState* blend = nullptr;
    FLOAT blend_factor[4] = {};
    UINT sample_mask = 0xffffffff;
    ID3D11DepthStencilState* ds = nullptr;
    UINT stencil_ref = 0;
    D3D11_VIEWPORT viewport{};
    UINT viewports = 1;
    D3D11_RECT scissor{};
    UINT scissors = 1;
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11DepthStencilView* dsv = nullptr;

    explicit D3dSaved(ID3D11DeviceContext* ctx) : c(ctx) {
        c->IAGetInputLayout(&layout);
        c->IAGetPrimitiveTopology(&topology);
        c->IAGetVertexBuffers(0, 1, &vb, &vb_stride, &vb_offset);
        c->IAGetIndexBuffer(&ib, &ib_format, &ib_offset);
        c->VSGetShader(&vs, nullptr, nullptr);
        c->PSGetShader(&ps, nullptr, nullptr);
        c->VSGetConstantBuffers(0, 1, &vs_cb);
        c->PSGetConstantBuffers(0, 1, &ps_cb);
        c->PSGetShaderResources(0, 3, srv);
        c->PSGetSamplers(0, 3, sampler);
        c->RSGetState(&rs);
        c->OMGetBlendState(&blend, blend_factor, &sample_mask);
        c->OMGetDepthStencilState(&ds, &stencil_ref);
        c->RSGetViewports(&viewports, &viewport);
        c->RSGetScissorRects(&scissors, &scissor);
        c->OMGetRenderTargets(1, &rtv, &dsv);
    }
    ~D3dSaved() {
        c->IASetInputLayout(layout);
        c->IASetPrimitiveTopology(topology);
        c->IASetVertexBuffers(0, 1, &vb, &vb_stride, &vb_offset);
        c->IASetIndexBuffer(ib, ib_format, ib_offset);
        c->VSSetShader(vs, nullptr, 0);
        c->PSSetShader(ps, nullptr, 0);
        c->VSSetConstantBuffers(0, 1, &vs_cb);
        c->PSSetConstantBuffers(0, 1, &ps_cb);
        c->PSSetShaderResources(0, 3, srv);
        c->PSSetSamplers(0, 3, sampler);
        c->RSSetState(rs);
        c->OMSetBlendState(blend, blend_factor, sample_mask);
        c->OMSetDepthStencilState(ds, stencil_ref);
        c->RSSetViewports(viewports, &viewport);
        c->RSSetScissorRects(scissors, &scissor);
        c->OMSetRenderTargets(1, &rtv, dsv);
        auto release = [](auto*& p) {
            if (p) p->Release();
            p = nullptr;
        };
        release(layout);
        release(vb);
        release(ib);
        release(vs);
        release(ps);
        release(vs_cb);
        release(ps_cb);
        for (auto*& s : srv) release(s);
        for (auto*& s : sampler) release(s);
        release(rs);
        release(blend);
        release(ds);
        release(rtv);
        release(dsv);
    }
    D3dSaved(const D3dSaved&) = delete;
    D3dSaved& operator=(const D3dSaved&) = delete;
};
#endif

} // namespace

struct ShaderChain::Impl {
    enum class Api { None, D3d11, Gl } api = Api::None;
    libra_gl_filter_chain_t gl_chain = nullptr;
    Gl gl;
#ifdef _WIN32
    libra_d3d11_filter_chain_t d3d_chain = nullptr;
    ID3D11Device* device = nullptr;  // SDL's
    ID3D11DeviceContext* context = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    ID3D11Texture2D* srv_of = nullptr;  // the view keeps it alive, so the pointer can't be reused
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11Texture2D* rtv_of = nullptr;
#endif
    ~Impl() {
        if (gl_chain) lib().gl_free(&gl_chain);
#ifdef _WIN32
        if (d3d_chain) lib().d3d11_free(&d3d_chain);
        if (srv) srv->Release();
        if (rtv) rtv->Release();
        if (context) context->Release();
#endif
    }
};

ShaderChain::ShaderChain(SDL_Renderer* r) : r_(r) {}

ShaderChain::~ShaderChain() { release(); }

bool ShaderChain::library_found(std::string& why) {
    why = lib().why;
    return lib().so != nullptr;
}

bool ShaderChain::loaded() const { return impl_ != nullptr; }

void ShaderChain::unload() {
    release();
    preset_.clear();
    failure_.clear();
}

bool ShaderChain::remake(SDL_Renderer* r, std::string& error) {
    release();
    r_ = r;
    if (!r || preset_.empty()) return preset_.empty();
    const std::filesystem::path preset = preset_;
    if (load(preset, error)) return true;
    preset_ = preset;  // the next device may do better
    return false;
}

std::string ShaderChain::take_failure() { return std::exchange(failure_, {}); }

SDL_Texture* ShaderChain::fail(const std::string& why) {
    SDL_Log("Shader: it stopped working: %s", why.c_str());
    release();
    preset_.clear();
    failure_ = why;
    return nullptr;
}

void ShaderChain::release() {
    if (impl_ && r_) SDL_FlushRenderer(r_);  // nothing queued may still use the chain's textures
    impl_.reset();
    if (out_) SDL_DestroyTexture(out_);
    out_ = nullptr;
    out_w_ = out_h_ = 0;
}

bool ShaderChain::load(const std::filesystem::path& preset_file, std::string& error) {
    unload();
    Lib& l = lib();
    if (!l.so) {
        error = l.why;
        return false;
    }
    const char* renderer = SDL_GetRendererName(r_);
    const std::string name = renderer ? renderer : "";
    auto impl = std::make_unique<Impl>();
    if (name == "direct3d11") {
#ifdef _WIN32
        impl->api = Impl::Api::D3d11;
        impl->device = static_cast<ID3D11Device*>(
            SDL_GetPointerProperty(SDL_GetRendererProperties(r_), SDL_PROP_RENDERER_D3D11_DEVICE_POINTER, nullptr));
        if (impl->device) impl->device->GetImmediateContext(&impl->context);
#endif
    } else if (name == "opengl") {
        impl->api = Impl::Api::Gl;
        if (!impl->gl.load()) impl->api = Impl::Api::None;
    }
    if (impl->api == Impl::Api::None
#ifdef _WIN32
        || (impl->api == Impl::Api::D3d11 && !impl->context)
#endif
    ) {
        error = "shaders need Direct3D 11 or OpenGL, and the picture is drawn with " + name;
        return false;
    }

    libra_shader_preset_t preset = nullptr;
    std::string file;
    try {
        file = path_to_utf8(preset_file);
    } catch (const std::exception&) {  // half a character, which Windows allows in a name
        error = "its name can't be read";
        return false;
    }
    if (libra_error_t e = l.preset_create(file.c_str(), &preset)) {
        error = take_error(e);
        return false;
    }
    // Making the chain loads its pictures (LUTs) with the device: SDL's queued drawing goes
    // first, and its state is put back after.
    SDL_FlushRenderer(r_);
    libra_error_t e = nullptr;
    if (impl->api == Impl::Api::Gl) {
        GLint major = 0, minor = 0;
        impl->gl.GetIntegerv(kGlMajor, &major);
        impl->gl.GetIntegerv(kGlMinor, &minor);
        filter_chain_gl_opt_t opt{};
        opt.version = api_version();
        opt.glsl_version = 330;
        opt.use_dsa = major > 4 || (major == 4 && minor >= 5);
        SDL_Log("Shader: OpenGL %d.%d%s", major, minor, opt.use_dsa ? "" : " (no direct state access: no shader cache)");
        GlSaved saved;
        saved.save(impl->gl);
        e = l.gl_create(&preset, gl_loader, &opt, &impl->gl_chain);
        saved.restore(impl->gl);
    }
#ifdef _WIN32
    if (impl->api == Impl::Api::D3d11) {
        filter_chain_d3d11_opt_t opt{};
        opt.version = api_version();
        D3dSaved saved(impl->context);
        e = l.d3d11_create(&preset, impl->device, &opt, &impl->d3d_chain);
    }
#endif
    if (e) {
        error = take_error(e);
        return false;
    }
    impl_ = std::move(impl);
    preset_ = preset_file;
    return true;
}

SDL_Texture* ShaderChain::run(SDL_Texture* src, int src_w, int src_h, int out_w, int out_h, std::uint64_t frame) {
    if (!impl_ || !src || out_w < 1 || out_h < 1) return nullptr;
    if (!out_ || out_w_ != out_w || out_h_ != out_h) {
        if (out_) SDL_DestroyTexture(out_);
        out_ = SDL_CreateTexture(r_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, out_w, out_h);
        out_w_ = out_w;
        out_h_ = out_h;
        if (!out_) return fail(SDL_GetError());
    }
    SDL_FlushRenderer(r_);  // the frame's upload and everything drawn so far, first
    const SDL_PropertiesID in_props = SDL_GetTextureProperties(src);
    const SDL_PropertiesID out_props = SDL_GetTextureProperties(out_);
    libra_error_t e = nullptr;
    if (impl_->api == Impl::Api::Gl) {
        const GLuint in_tex = GLuint(SDL_GetNumberProperty(in_props, SDL_PROP_TEXTURE_OPENGL_TEXTURE_NUMBER, 0));
        const GLuint out_tex = GLuint(SDL_GetNumberProperty(out_props, SDL_PROP_TEXTURE_OPENGL_TEXTURE_NUMBER, 0));
        const auto in_target = SDL_GetNumberProperty(in_props, SDL_PROP_TEXTURE_OPENGL_TEXTURE_TARGET_NUMBER, 0);
        if (!in_tex || !out_tex || in_target != kGlTexture2d) return fail("the picture's texture can't be used");
        const libra_image_gl_t in{in_tex, kGlRgba8, std::uint32_t(src_w), std::uint32_t(src_h)};
        const libra_image_gl_t out{out_tex, kGlRgba8, std::uint32_t(out_w), std::uint32_t(out_h)};
        GlSaved saved;
        saved.save(impl_->gl);
        // The chain samples with mipmap filters; SDL's texture has one level, and without
        // saying so it isn't complete and reads as black. (SDL binds its textures again.)
        impl_->gl.BindTexture(kGlTexture2d, in_tex);
        impl_->gl.TexParameteri(kGlTexture2d, kGlTextureMaxLevel, 0);
        impl_->gl.BindTexture(kGlTexture2d, 0);
        e = lib().gl_frame(&impl_->gl_chain, std::size_t(frame), in, out, nullptr, nullptr, nullptr);
        saved.restore(impl_->gl);
    }
#ifdef _WIN32
    if (impl_->api == Impl::Api::D3d11) {
        auto* in_tex = static_cast<ID3D11Texture2D*>(SDL_GetPointerProperty(in_props, SDL_PROP_TEXTURE_D3D11_TEXTURE_POINTER, nullptr));
        auto* out_tex = static_cast<ID3D11Texture2D*>(SDL_GetPointerProperty(out_props, SDL_PROP_TEXTURE_D3D11_TEXTURE_POINTER, nullptr));
        if (!in_tex || !out_tex) return fail("the picture's texture can't be used");
        if (in_tex != impl_->srv_of) {
            if (impl_->srv) impl_->srv->Release();
            impl_->srv = nullptr;
            impl_->srv_of = nullptr;
            if (FAILED(impl_->device->CreateShaderResourceView(in_tex, nullptr, &impl_->srv))) return fail("Direct3D can't read the picture");
            impl_->srv_of = in_tex;
        }
        if (out_tex != impl_->rtv_of) {
            if (impl_->rtv) impl_->rtv->Release();
            impl_->rtv = nullptr;
            impl_->rtv_of = nullptr;
            if (FAILED(impl_->device->CreateRenderTargetView(out_tex, nullptr, &impl_->rtv))) return fail("Direct3D can't draw the result");
            impl_->rtv_of = out_tex;
        }
        D3dSaved saved(impl_->context);
        e = lib().d3d11_frame(&impl_->d3d_chain, nullptr, std::size_t(frame), impl_->srv, impl_->rtv, nullptr, nullptr,
                              nullptr);
    }
#endif
    if (e) return fail(take_error(e));
    return out_;
}

} // namespace offroad
