#include "overlay_opengl.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include "overlay_candidate_bitmap.h"
#include "overlay_candidate_layout.h"

namespace gamemate::overlay {
namespace {
// Standard OpenGL 1.2–3.3 constants missing from Windows SDK's GL 1.1 <GL/gl.h>.
constexpr GLenum kGlBgra = 0x80E1;
constexpr GLenum kGlClampToEdge = 0x812F;
constexpr GLenum kGlTexture0 = 0x84C0;
constexpr GLenum kGlActiveTexture = 0x84E0;
constexpr GLenum kGlArrayBuffer = 0x8892;
constexpr GLenum kGlArrayBufferBinding = 0x8894;
constexpr GLenum kGlStaticDraw = 0x88E4;
constexpr GLenum kGlPixelPackBuffer = 0x88EB;
constexpr GLenum kGlPixelUnpackBuffer = 0x88EC;
constexpr GLenum kGlPixelPackBufferBinding = 0x88ED;
constexpr GLenum kGlPixelUnpackBufferBinding = 0x88EF;
constexpr GLenum kGlFragmentShader = 0x8B30;
constexpr GLenum kGlVertexShader = 0x8B31;
constexpr GLenum kGlCompileStatus = 0x8B81;
constexpr GLenum kGlLinkStatus = 0x8B82;
constexpr GLenum kGlCurrentProgram = 0x8B8D;
constexpr GLenum kGlBlendDstRgb = 0x80C8;
constexpr GLenum kGlBlendSrcRgb = 0x80C9;
constexpr GLenum kGlBlendDstAlpha = 0x80CA;
constexpr GLenum kGlBlendSrcAlpha = 0x80CB;
constexpr GLenum kGlBlendEquationRgb = 0x8009;
constexpr GLenum kGlBlendEquationAlpha = 0x883D;
constexpr GLenum kGlFuncAdd = 0x8006;
constexpr GLenum kGlDrawFramebuffer = 0x8CA9;
constexpr GLenum kGlReadFramebuffer = 0x8CA8;
constexpr GLenum kGlDrawFramebufferBinding = 0x8CA6;
constexpr GLenum kGlReadFramebufferBinding = 0x8CAA;
constexpr GLenum kGlFramebufferSrgb = 0x8DB9;
constexpr GLenum kGlVertexArrayBinding = 0x85B5;
constexpr GLenum kGlSamplerBinding = 0x8919;
constexpr GLenum kGlMajorVersion = 0x821B;
constexpr GLenum kGlMinorVersion = 0x821C;
constexpr GLenum kGlContextProfileMask = 0x9126;
constexpr GLint kGlContextCoreProfileBit = 0x00000001;

using GLchar = char;
using GLsizeiptr = ptrdiff_t;

using FnCreateShader = GLuint(APIENTRY*)(GLenum);
using FnShaderSource = void(APIENTRY*)(GLuint, GLsizei, const GLchar* const*, const GLint*);
using FnCompileShader = void(APIENTRY*)(GLuint);
using FnGetShaderiv = void(APIENTRY*)(GLuint, GLenum, GLint*);
using FnDeleteShader = void(APIENTRY*)(GLuint);
using FnCreateProgram = GLuint(APIENTRY*)();
using FnAttachShader = void(APIENTRY*)(GLuint, GLuint);
using FnBindAttribLocation = void(APIENTRY*)(GLuint, GLuint, const GLchar*);
using FnLinkProgram = void(APIENTRY*)(GLuint);
using FnGetProgramiv = void(APIENTRY*)(GLuint, GLenum, GLint*);
using FnDeleteProgram = void(APIENTRY*)(GLuint);
using FnUseProgram = void(APIENTRY*)(GLuint);
using FnGetUniformLocation = GLint(APIENTRY*)(GLuint, const GLchar*);
using FnUniform1i = void(APIENTRY*)(GLint, GLint);
using FnUniform1f = void(APIENTRY*)(GLint, GLfloat);
using FnUniform4f = void(APIENTRY*)(GLint, GLfloat, GLfloat, GLfloat, GLfloat);
using FnActiveTexture = void(APIENTRY*)(GLenum);
using FnGenBuffers = void(APIENTRY*)(GLsizei, GLuint*);
using FnDeleteBuffers = void(APIENTRY*)(GLsizei, const GLuint*);
using FnBindBuffer = void(APIENTRY*)(GLenum, GLuint);
using FnBufferData = void(APIENTRY*)(GLenum, GLsizeiptr, const void*, GLenum);
using FnEnableVertexAttribArray = void(APIENTRY*)(GLuint);
using FnVertexAttribPointer = void(APIENTRY*)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*);
using FnGenVertexArrays = void(APIENTRY*)(GLsizei, GLuint*);
using FnDeleteVertexArrays = void(APIENTRY*)(GLsizei, const GLuint*);
using FnBindVertexArray = void(APIENTRY*)(GLuint);
using FnBindFramebuffer = void(APIENTRY*)(GLenum, GLuint);
using FnBindSampler = void(APIENTRY*)(GLuint, GLuint);
using FnBlendFuncSeparate = void(APIENTRY*)(GLenum, GLenum, GLenum, GLenum);
using FnBlendEquationSeparate = void(APIENTRY*)(GLenum, GLenum);

struct GlProcs {
  FnCreateShader create_shader = nullptr;
  FnShaderSource shader_source = nullptr;
  FnCompileShader compile_shader = nullptr;
  FnGetShaderiv get_shaderiv = nullptr;
  FnDeleteShader delete_shader = nullptr;
  FnCreateProgram create_program = nullptr;
  FnAttachShader attach_shader = nullptr;
  FnBindAttribLocation bind_attrib_location = nullptr;
  FnLinkProgram link_program = nullptr;
  FnGetProgramiv get_programiv = nullptr;
  FnDeleteProgram delete_program = nullptr;
  FnUseProgram use_program = nullptr;
  FnGetUniformLocation get_uniform_location = nullptr;
  FnUniform1i uniform1i = nullptr;
  FnUniform1f uniform1f = nullptr;
  FnUniform4f uniform4f = nullptr;
  FnActiveTexture active_texture = nullptr;
  FnGenBuffers gen_buffers = nullptr;
  FnDeleteBuffers delete_buffers = nullptr;
  FnBindBuffer bind_buffer = nullptr;
  FnBufferData buffer_data = nullptr;
  FnEnableVertexAttribArray enable_vertex_attrib_array = nullptr;
  FnVertexAttribPointer vertex_attrib_pointer = nullptr;
  FnGenVertexArrays gen_vertex_arrays = nullptr;
  FnDeleteVertexArrays delete_vertex_arrays = nullptr;
  FnBindVertexArray bind_vertex_array = nullptr;
  FnBindFramebuffer bind_framebuffer = nullptr;
  FnBindSampler bind_sampler = nullptr;
  FnBlendFuncSeparate blend_func_separate = nullptr;
  FnBlendEquationSeparate blend_equation_separate = nullptr;

  template <typename T>
  static T Load(const char* name) {
    return reinterpret_cast<T>(wglGetProcAddress(name));
  }

  void Init() {
    create_shader = Load<FnCreateShader>("glCreateShader");
    shader_source = Load<FnShaderSource>("glShaderSource");
    compile_shader = Load<FnCompileShader>("glCompileShader");
    get_shaderiv = Load<FnGetShaderiv>("glGetShaderiv");
    delete_shader = Load<FnDeleteShader>("glDeleteShader");
    create_program = Load<FnCreateProgram>("glCreateProgram");
    attach_shader = Load<FnAttachShader>("glAttachShader");
    bind_attrib_location = Load<FnBindAttribLocation>("glBindAttribLocation");
    link_program = Load<FnLinkProgram>("glLinkProgram");
    get_programiv = Load<FnGetProgramiv>("glGetProgramiv");
    delete_program = Load<FnDeleteProgram>("glDeleteProgram");
    use_program = Load<FnUseProgram>("glUseProgram");
    get_uniform_location = Load<FnGetUniformLocation>("glGetUniformLocation");
    uniform1i = Load<FnUniform1i>("glUniform1i");
    uniform1f = Load<FnUniform1f>("glUniform1f");
    uniform4f = Load<FnUniform4f>("glUniform4f");
    active_texture = Load<FnActiveTexture>("glActiveTexture");
    gen_buffers = Load<FnGenBuffers>("glGenBuffers");
    delete_buffers = Load<FnDeleteBuffers>("glDeleteBuffers");
    bind_buffer = Load<FnBindBuffer>("glBindBuffer");
    buffer_data = Load<FnBufferData>("glBufferData");
    enable_vertex_attrib_array = Load<FnEnableVertexAttribArray>("glEnableVertexAttribArray");
    vertex_attrib_pointer = Load<FnVertexAttribPointer>("glVertexAttribPointer");
    gen_vertex_arrays = Load<FnGenVertexArrays>("glGenVertexArrays");
    delete_vertex_arrays = Load<FnDeleteVertexArrays>("glDeleteVertexArrays");
    bind_vertex_array = Load<FnBindVertexArray>("glBindVertexArray");
    bind_framebuffer = Load<FnBindFramebuffer>("glBindFramebuffer");
    bind_sampler = Load<FnBindSampler>("glBindSampler");
    blend_func_separate = Load<FnBlendFuncSeparate>("glBlendFuncSeparate");
    blend_equation_separate = Load<FnBlendEquationSeparate>("glBlendEquationSeparate");
  }

  bool HasShaders() const {
    return create_shader && shader_source && compile_shader && get_shaderiv && delete_shader &&
           create_program && attach_shader && link_program && get_programiv && delete_program &&
           use_program && get_uniform_location && uniform1i && uniform1f && uniform4f &&
           gen_buffers && delete_buffers && bind_buffer && buffer_data &&
           enable_vertex_attrib_array && vertex_attrib_pointer;
  }
};

GlProcs gl_procs{};

constexpr char kCoreVs[] = R"(
#version 330 core
layout(location = 0) in vec2 aPos;
uniform vec4 uRect;
out vec2 vUv;
void main() {
  vec2 pos = mix(uRect.xy, uRect.zw, aPos);
  gl_Position = vec4(pos, 0.0, 1.0);
  vUv = aPos;
}
)";

constexpr char kCoreFs[] = R"(
#version 330 core
in vec2 vUv;
uniform sampler2D uTex;
uniform float uOpacity;
out vec4 fragColor;
void main() {
  fragColor = texture(uTex, vUv) * uOpacity;
}
)";

constexpr char kCompatVs[] = R"(
#version 120
attribute vec2 aPos;
uniform vec4 uRect;
varying vec2 vUv;
void main() {
  vec2 pos = mix(uRect.xy, uRect.zw, aPos);
  gl_Position = vec4(pos, 0.0, 1.0);
  vUv = aPos;
}
)";

constexpr char kCompatFs[] = R"(
#version 120
varying vec2 vUv;
uniform sampler2D uTex;
uniform float uOpacity;
void main() {
  gl_FragColor = texture2D(uTex, vUv) * uOpacity;
}
)";

GLuint CompileShader(GLenum type, const char* source) {
  const GLuint shader = gl_procs.create_shader(type);
  if (!shader) return 0;
  gl_procs.shader_source(shader, 1, &source, nullptr);
  gl_procs.compile_shader(shader);
  GLint ok = 0;
  gl_procs.get_shaderiv(shader, kGlCompileStatus, &ok);
  if (!ok) {
    gl_procs.delete_shader(shader);
    return 0;
  }
  return shader;
}

void DrainGlErrors() {
  for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; ++i) {}
}
}  // namespace

void OpenGLRenderer::Reset() {
  const bool same_ctx = context_ && wglGetCurrentContext() == context_;
  if (same_ctx) {
    if (texture_) glDeleteTextures(1, &texture_);
    for (int i = 0; i < kCursorCount; ++i) {
      if (cursor_textures_[i]) glDeleteTextures(1, &cursor_textures_[i]);
    }
    if (candidate_texture_) glDeleteTextures(1, &candidate_texture_);
    if (vbo_ && gl_procs.delete_buffers) gl_procs.delete_buffers(1, &vbo_);
    if (vao_ && gl_procs.delete_vertex_arrays) gl_procs.delete_vertex_arrays(1, &vao_);
    if (program_ && gl_procs.delete_program) gl_procs.delete_program(program_);
  }
  context_ = nullptr;
  use_shaders_ = false;
  core_profile_ = false;
  program_ = 0;
  vao_ = 0;
  vbo_ = 0;
  loc_rect_ = loc_opacity_ = loc_tex_ = -1;
  texture_ = 0;
  for (int i = 0; i < kCursorCount; ++i) cursor_textures_[i] = 0;
  candidate_texture_ = 0;
  width_ = height_ = 0;
  frame_ = -1;
  candidates_ = {};
  candidate_frame_ = -1;
  candidate_dpi_ = 0;
  candidate_width_ = candidate_height_ = 0;
  capture_scratch_.clear();
}

bool OpenGLRenderer::CompileShaderProgram(bool core_profile) {
  if (!gl_procs.HasShaders()) return false;
  GLuint vs = CompileShader(kGlVertexShader, core_profile ? kCoreVs : kCompatVs);
  GLuint fs = CompileShader(kGlFragmentShader, core_profile ? kCoreFs : kCompatFs);
  if ((!vs || !fs) && core_profile) {
    if (vs) gl_procs.delete_shader(vs);
    if (fs) gl_procs.delete_shader(fs);
    vs = CompileShader(kGlVertexShader, kCompatVs);
    fs = CompileShader(kGlFragmentShader, kCompatFs);
  }
  if (!vs || !fs) {
    if (vs) gl_procs.delete_shader(vs);
    if (fs) gl_procs.delete_shader(fs);
    return false;
  }
  GLuint prog = gl_procs.create_program();
  if (!prog) {
    gl_procs.delete_shader(vs);
    gl_procs.delete_shader(fs);
    return false;
  }
  gl_procs.attach_shader(prog, vs);
  gl_procs.attach_shader(prog, fs);
  if (gl_procs.bind_attrib_location) gl_procs.bind_attrib_location(prog, 0, "aPos");
  gl_procs.link_program(prog);
  gl_procs.delete_shader(vs);
  gl_procs.delete_shader(fs);
  GLint ok = 0;
  gl_procs.get_programiv(prog, kGlLinkStatus, &ok);
  if (!ok) {
    gl_procs.delete_program(prog);
    return false;
  }
  program_ = prog;
  loc_rect_ = gl_procs.get_uniform_location(program_, "uRect");
  loc_opacity_ = gl_procs.get_uniform_location(program_, "uOpacity");
  loc_tex_ = gl_procs.get_uniform_location(program_, "uTex");
  return true;
}

void OpenGLRenderer::UploadTexture(GLuint tex, const void* pixels, int width, int height, bool allocate) {
  if (!tex || !pixels || width <= 0 || height <= 0) return;
  GLint prev_unpack_pbo = 0;
  if (gl_procs.bind_buffer) {
    glGetIntegerv(kGlPixelUnpackBufferBinding, &prev_unpack_pbo);
    if (prev_unpack_pbo) gl_procs.bind_buffer(kGlPixelUnpackBuffer, 0);
  }
  GLint prev_align = 4, prev_row = 0, prev_skip_rows = 0, prev_skip_pixels = 0;
  glGetIntegerv(GL_UNPACK_ALIGNMENT, &prev_align);
  glGetIntegerv(GL_UNPACK_ROW_LENGTH, &prev_row);
  glGetIntegerv(GL_UNPACK_SKIP_ROWS, &prev_skip_rows);
  glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &prev_skip_pixels);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);

  glBindTexture(GL_TEXTURE_2D, tex);
  if (allocate) {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, kGlClampToEdge);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, kGlClampToEdge);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, kGlBgra, GL_UNSIGNED_BYTE, pixels);
  } else {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, kGlBgra, GL_UNSIGNED_BYTE, pixels);
  }

  glPixelStorei(GL_UNPACK_ALIGNMENT, prev_align);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, prev_row);
  glPixelStorei(GL_UNPACK_SKIP_ROWS, prev_skip_rows);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, prev_skip_pixels);
  if (gl_procs.bind_buffer && prev_unpack_pbo) gl_procs.bind_buffer(kGlPixelUnpackBuffer, static_cast<GLuint>(prev_unpack_pbo));
}

bool OpenGLRenderer::EnsureInitialized(HGLRC ctx) {
  if (context_ == ctx && cursor_textures_[0]) return true;
  Reset();
  context_ = ctx;
  gl_procs.Init();
  DrainGlErrors();

  GLint major = 0, minor = 0, profile_mask = 0;
  glGetIntegerv(kGlMajorVersion, &major);
  glGetIntegerv(kGlMinorVersion, &minor);
  if (glGetError() == GL_NO_ERROR && major >= 3) {
    glGetIntegerv(kGlContextProfileMask, &profile_mask);
    if (glGetError() == GL_NO_ERROR) {
      core_profile_ = (profile_mask & kGlContextCoreProfileBit) != 0;
    }
  } else {
    DrainGlErrors();
    core_profile_ = false;
  }

  const bool prefer_core_shader = core_profile_ || (major > 3 || (major == 3 && minor >= 3));
  if (CompileShaderProgram(prefer_core_shader)) {
    use_shaders_ = true;
    GLint prev_vao = 0, prev_vbo = 0;
    if (gl_procs.gen_vertex_arrays && gl_procs.bind_vertex_array) {
      glGetIntegerv(kGlVertexArrayBinding, &prev_vao);
      gl_procs.gen_vertex_arrays(1, &vao_);
      gl_procs.bind_vertex_array(vao_);
    }
    glGetIntegerv(kGlArrayBufferBinding, &prev_vbo);
    gl_procs.gen_buffers(1, &vbo_);
    gl_procs.bind_buffer(kGlArrayBuffer, vbo_);
    const float quad[8] = {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f};
    gl_procs.buffer_data(kGlArrayBuffer, sizeof(quad), quad, kGlStaticDraw);
    if (vao_) {
      gl_procs.enable_vertex_attrib_array(0);
      gl_procs.vertex_attrib_pointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
      gl_procs.bind_vertex_array(static_cast<GLuint>(prev_vao));
    }
    gl_procs.bind_buffer(kGlArrayBuffer, static_cast<GLuint>(prev_vbo));
  } else if (core_profile_) {
    Reset();
    return false;
  }

  GLint prev_active = kGlTexture0;
  if (gl_procs.active_texture) {
    glGetIntegerv(kGlActiveTexture, &prev_active);
    gl_procs.active_texture(kGlTexture0);
  }
  GLint prev_tex = 0;
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex);

  unsigned char cursor_pixels[kCursorSize * kCursorSize * 4]{};
  glGenTextures(kCursorCount, cursor_textures_);
  for (int i = 0; i < kCursorCount; ++i) {
    PaintCursorGlyph(i, cursor_pixels, kCursorSize * 4);
    UploadTexture(cursor_textures_[i], cursor_pixels, kCursorSize, kCursorSize, true);
  }

  glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prev_tex));
  if (gl_procs.active_texture) gl_procs.active_texture(static_cast<GLenum>(prev_active));
  DrainGlErrors();
  return cursor_textures_[0] != 0;
}

void OpenGLRenderer::UpdateCandidates(Shared& shared, const RECT& client, UINT dpi) {
  Candidates snapshot;
  LONG frame = 0;
  if (!ReadCandidates(shared, snapshot, &frame)) return;
  const auto bounds = CandidateBounds(shared, snapshot, dpi, client);
  const int width = bounds.right - bounds.left;
  const int height = bounds.bottom - bounds.top;
  const bool light = Read(shared.ime_light_theme) != 0;
  if (candidate_frame_ == frame && candidate_dpi_ == dpi && candidate_width_ == width && candidate_height_ == height && candidate_light_ == light) return;
  candidates_ = snapshot;
  candidate_frame_ = frame;
  candidate_dpi_ = dpi;
  candidate_width_ = width;
  candidate_height_ = height;
  candidate_light_ = light;
  if (candidate_texture_) {
    glDeleteTextures(1, &candidate_texture_);
    candidate_texture_ = 0;
  }
  if (!snapshot.count || width <= 0 || height <= 0) return;
  const auto pixels = CandidateBitmap(snapshot, dpi, width, height, light);
  if (pixels.empty()) return;
  glGenTextures(1, &candidate_texture_);
  UploadTexture(candidate_texture_, pixels.data(), width, height, true);
}

void OpenGLRenderer::CaptureBackBuffer(int width, int height, Shared& shared, LONG request_id) {
  int out_w = 0, out_h = 0;
  LONG err = E_FAIL;
  if (width > 0 && height > 0) {
    GLint prev_pack_pbo = 0;
    if (gl_procs.bind_buffer) {
      glGetIntegerv(kGlPixelPackBufferBinding, &prev_pack_pbo);
      if (prev_pack_pbo) gl_procs.bind_buffer(kGlPixelPackBuffer, 0);
    }
    GLint prev_read_buf = GL_BACK;
    glGetIntegerv(GL_READ_BUFFER, &prev_read_buf);
    GLint prev_align = 4, prev_row = 0, prev_skip_rows = 0, prev_skip_pixels = 0;
    glGetIntegerv(GL_PACK_ALIGNMENT, &prev_align);
    glGetIntegerv(GL_PACK_ROW_LENGTH, &prev_row);
    glGetIntegerv(GL_PACK_SKIP_ROWS, &prev_skip_rows);
    glGetIntegerv(GL_PACK_SKIP_PIXELS, &prev_skip_pixels);

    glReadBuffer(GL_BACK);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    glPixelStorei(GL_PACK_SKIP_ROWS, 0);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 0);

    const size_t bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    if (capture_scratch_.size() < bytes) capture_scratch_.resize(bytes);
    DrainGlErrors();
    glReadPixels(0, 0, width, height, kGlBgra, GL_UNSIGNED_BYTE, capture_scratch_.data());
    if (glGetError() == GL_NO_ERROR) {
      if (WriteCaptureFrame(shared.capture_mapping, capture_scratch_.data(), width, height,
                            static_cast<size_t>(width) * 4, CapturePixelFormat::Bgra8, out_w, out_h, true)) {
        err = 0;
      } else {
        err = E_HANDLE;
      }
    }

    glPixelStorei(GL_PACK_ALIGNMENT, prev_align);
    glPixelStorei(GL_PACK_ROW_LENGTH, prev_row);
    glPixelStorei(GL_PACK_SKIP_ROWS, prev_skip_rows);
    glPixelStorei(GL_PACK_SKIP_PIXELS, prev_skip_pixels);
    glReadBuffer(static_cast<GLenum>(prev_read_buf));
    if (gl_procs.bind_buffer && prev_pack_pbo) gl_procs.bind_buffer(kGlPixelPackBuffer, static_cast<GLuint>(prev_pack_pbo));
  }
  InterlockedExchange(&shared.capture_width, err == 0 ? out_w : 0);
  InterlockedExchange(&shared.capture_height, err == 0 ? out_h : 0);
  InterlockedExchange(&shared.capture_error, err);
  InterlockedExchange(&shared.capture_done, request_id);
}

void OpenGLRenderer::DrawQuad(GLuint tex, float x, float y, float w, float h, int fb_w, int fb_h, float opacity) {
  if (!tex || w <= 0.0f || h <= 0.0f || fb_w <= 0 || fb_h <= 0) return;
  glBindTexture(GL_TEXTURE_2D, tex);
  if (use_shaders_) {
    const float x0 = (x / static_cast<float>(fb_w)) * 2.0f - 1.0f;
    const float x1 = ((x + w) / static_cast<float>(fb_w)) * 2.0f - 1.0f;
    const float y0 = 1.0f - (y / static_cast<float>(fb_h)) * 2.0f;
    const float y1 = 1.0f - ((y + h) / static_cast<float>(fb_h)) * 2.0f;
    gl_procs.uniform4f(loc_rect_, x0, y0, x1, y1);
    gl_procs.uniform1f(loc_opacity_, opacity);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  } else {
    glColor4f(opacity, opacity, opacity, opacity);
    glBegin(GL_QUADS);
    glTexCoord2f(0.0f, 0.0f); glVertex2f(x, y);
    glTexCoord2f(1.0f, 0.0f); glVertex2f(x + w, y);
    glTexCoord2f(1.0f, 1.0f); glVertex2f(x + w, y + h);
    glTexCoord2f(0.0f, 1.0f); glVertex2f(x, y + h);
    glEnd();
  }
}

bool OpenGLRenderer::Draw(HDC dc, Shared& shared) {
  if (!dc || !Read(shared.visible)) return false;
  const HGLRC ctx = wglGetCurrentContext();
  if (!ctx) return false;
  const HWND target_win = WindowFromDC(dc);
  const HWND root_window = UnpackHwnd(shared.target_window);
  if (!target_win || !IsWindow(target_win) ||
      (target_win != root_window && GetAncestor(target_win, GA_ROOT) != root_window)) {
    return false;
  }
  RECT client{};
  if (!GetClientRect(target_win, &client) || client.right <= 0 || client.bottom <= 0) return false;
  const int fb_w = client.right;
  const int fb_h = client.bottom;

  if (!EnsureInitialized(ctx)) return false;

  // Save essential GL state without deprecated calls on Core Profile.
  GLint prev_draw_fbo = 0, prev_read_fbo = 0;
  if (gl_procs.bind_framebuffer) {
    glGetIntegerv(kGlDrawFramebufferBinding, &prev_draw_fbo);
    glGetIntegerv(kGlReadFramebufferBinding, &prev_read_fbo);
    gl_procs.bind_framebuffer(kGlDrawFramebuffer, 0);
    gl_procs.bind_framebuffer(kGlReadFramebuffer, 0);
  }
  GLint prev_program = 0;
  if (gl_procs.use_program) glGetIntegerv(kGlCurrentProgram, &prev_program);
  GLint prev_vao = 0;
  if (gl_procs.bind_vertex_array) glGetIntegerv(kGlVertexArrayBinding, &prev_vao);
  GLint prev_vbo = 0;
  if (gl_procs.bind_buffer) glGetIntegerv(kGlArrayBufferBinding, &prev_vbo);
  GLint prev_active_tex = kGlTexture0;
  if (gl_procs.active_texture) {
    glGetIntegerv(kGlActiveTexture, &prev_active_tex);
    gl_procs.active_texture(kGlTexture0);
  }
  GLint prev_tex2d = 0;
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex2d);
  GLint prev_sampler = 0;
  if (gl_procs.bind_sampler) {
    glGetIntegerv(kGlSamplerBinding, &prev_sampler);
    gl_procs.bind_sampler(0, 0);
  }
  GLint prev_viewport[4]{}, prev_scissor[4]{};
  glGetIntegerv(GL_VIEWPORT, prev_viewport);
  glGetIntegerv(GL_SCISSOR_BOX, prev_scissor);
  const GLboolean prev_scissor_test = glIsEnabled(GL_SCISSOR_TEST);
  const GLboolean prev_blend = glIsEnabled(GL_BLEND);
  const GLboolean prev_depth = glIsEnabled(GL_DEPTH_TEST);
  const GLboolean prev_stencil = glIsEnabled(GL_STENCIL_TEST);
  const GLboolean prev_cull = glIsEnabled(GL_CULL_FACE);
  const GLboolean prev_srgb = glIsEnabled(kGlFramebufferSrgb);
  GLboolean prev_color_mask[4]{GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
  glGetBooleanv(GL_COLOR_WRITEMASK, prev_color_mask);
  GLint prev_blend_src_rgb = GL_ONE, prev_blend_dst_rgb = GL_ZERO, prev_blend_src_a = GL_ONE, prev_blend_dst_a = GL_ZERO;
  GLint prev_blend_eq_rgb = kGlFuncAdd, prev_blend_eq_a = kGlFuncAdd;
  if (gl_procs.blend_func_separate) {
    glGetIntegerv(kGlBlendSrcRgb, &prev_blend_src_rgb);
    glGetIntegerv(kGlBlendDstRgb, &prev_blend_dst_rgb);
    glGetIntegerv(kGlBlendSrcAlpha, &prev_blend_src_a);
    glGetIntegerv(kGlBlendDstAlpha, &prev_blend_dst_a);
  } else {
    glGetIntegerv(GL_BLEND_SRC, &prev_blend_src_rgb);
    glGetIntegerv(GL_BLEND_DST, &prev_blend_dst_rgb);
  }
  if (gl_procs.blend_equation_separate) {
    glGetIntegerv(kGlBlendEquationRgb, &prev_blend_eq_rgb);
    glGetIntegerv(kGlBlendEquationAlpha, &prev_blend_eq_a);
  }
  GLint prev_poly[2]{GL_FILL, GL_FILL};
  glGetIntegerv(GL_POLYGON_MODE, prev_poly);
  DrainGlErrors();

  auto restore = [&]() {
    if (core_profile_) glPolygonMode(GL_FRONT_AND_BACK, static_cast<GLenum>(prev_poly[0]));
    else {
      glPolygonMode(GL_FRONT, static_cast<GLenum>(prev_poly[0]));
      glPolygonMode(GL_BACK, static_cast<GLenum>(prev_poly[1]));
    }
    glColorMask(prev_color_mask[0], prev_color_mask[1], prev_color_mask[2], prev_color_mask[3]);
    if (prev_srgb) glEnable(kGlFramebufferSrgb); else glDisable(kGlFramebufferSrgb);
    if (prev_cull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
    if (prev_stencil) glEnable(GL_STENCIL_TEST); else glDisable(GL_STENCIL_TEST);
    if (prev_depth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    if (gl_procs.blend_equation_separate) {
      gl_procs.blend_equation_separate(static_cast<GLenum>(prev_blend_eq_rgb), static_cast<GLenum>(prev_blend_eq_a));
    }
    if (gl_procs.blend_func_separate) {
      gl_procs.blend_func_separate(static_cast<GLenum>(prev_blend_src_rgb), static_cast<GLenum>(prev_blend_dst_rgb),
                                   static_cast<GLenum>(prev_blend_src_a), static_cast<GLenum>(prev_blend_dst_a));
    } else {
      glBlendFunc(static_cast<GLenum>(prev_blend_src_rgb), static_cast<GLenum>(prev_blend_dst_rgb));
    }
    if (prev_blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
    glScissor(prev_scissor[0], prev_scissor[1], prev_scissor[2], prev_scissor[3]);
    if (prev_scissor_test) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
    glViewport(prev_viewport[0], prev_viewport[1], prev_viewport[2], prev_viewport[3]);
    if (gl_procs.bind_sampler) gl_procs.bind_sampler(0, static_cast<GLuint>(prev_sampler));
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prev_tex2d));
    if (gl_procs.active_texture) gl_procs.active_texture(static_cast<GLenum>(prev_active_tex));
    if (gl_procs.bind_buffer) gl_procs.bind_buffer(kGlArrayBuffer, static_cast<GLuint>(prev_vbo));
    if (gl_procs.bind_vertex_array) gl_procs.bind_vertex_array(static_cast<GLuint>(prev_vao));
    if (gl_procs.use_program) gl_procs.use_program(static_cast<GLuint>(prev_program));
    if (gl_procs.bind_framebuffer) {
      gl_procs.bind_framebuffer(kGlDrawFramebuffer, static_cast<GLuint>(prev_draw_fbo));
      gl_procs.bind_framebuffer(kGlReadFramebuffer, static_cast<GLuint>(prev_read_fbo));
    }
    DrainGlErrors();
  };

  if (InterlockedCompareExchange(&shared.frame_lock, 1, 0)) { restore(); return false; }
  if (!ValidSize(shared.width, shared.height)) { InterlockedExchange(&shared.frame_lock, 0); restore(); return false; }
  bool need_alloc = false;
  if (width_ != shared.width || height_ != shared.height || !texture_) {
    if (!texture_) glGenTextures(1, &texture_);
    width_ = shared.width;
    height_ = shared.height;
    frame_ = -1;
    need_alloc = true;
  }
  const LONG current_frame = Read(shared.frame_number);
  if (frame_ != current_frame || need_alloc) {
    UploadTexture(texture_, shared.pixels, width_, height_, need_alloc);
    frame_ = current_frame;
  }
  InterlockedExchange(&shared.frame_lock, 0);

  // Capture clean game pixels BEFORE compositing the companion UI onto the backbuffer.
  const LONG capture_req = Read(shared.capture_request);
  if (capture_req != 0 && capture_req != Read(shared.capture_done)) {
    CaptureBackBuffer(fb_w, fb_h, shared, capture_req);
  }

  POINT origin{0, 0};
  if (target_win != root_window) MapWindowPoints(root_window, target_win, &origin, 1);
  const LONG overlay_left = shared.left + origin.x;
  const LONG overlay_top = shared.top + origin.y;
  const UINT dpi = GetDpiForWindow(root_window);
  const bool candidate_overlay = Read(shared.ime_active) && !Read(shared.collapsed) && Read(shared.interactive);
  if (candidate_overlay) UpdateCandidates(shared, client, dpi);

  glViewport(0, 0, fb_w, fb_h);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_CULL_FACE);
  glDisable(kGlFramebufferSrgb);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
  glEnable(GL_BLEND);
  if (gl_procs.blend_equation_separate) gl_procs.blend_equation_separate(kGlFuncAdd, kGlFuncAdd);
  if (gl_procs.blend_func_separate) {
    gl_procs.blend_func_separate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  } else {
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  }
  glEnable(GL_SCISSOR_TEST);

  bool legacy_pushed = false;
  if (use_shaders_) {
    gl_procs.use_program(program_);
    gl_procs.uniform1i(loc_tex_, 0);
    if (vao_) {
      gl_procs.bind_vertex_array(vao_);
    } else {
      gl_procs.bind_buffer(kGlArrayBuffer, vbo_);
      gl_procs.enable_vertex_attrib_array(0);
      gl_procs.vertex_attrib_pointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
    }
  } else {
    glPushAttrib(GL_ENABLE_BIT | GL_TEXTURE_BIT | GL_CURRENT_BIT | GL_TRANSFORM_BIT);
    legacy_pushed = true;
    glDisable(GL_LIGHTING);
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_FOG);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    glOrtho(0.0, static_cast<double>(fb_w), static_cast<double>(fb_h), 0.0, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
  }

  auto set_scissor_top_down = [fb_w, fb_h](LONG left, LONG top, LONG right, LONG bottom) -> bool {
    const LONG cl = std::clamp(left, 0L, static_cast<LONG>(fb_w));
    const LONG ct = std::clamp(top, 0L, static_cast<LONG>(fb_h));
    const LONG cr = std::clamp(right, 0L, static_cast<LONG>(fb_w));
    const LONG cb = std::clamp(bottom, 0L, static_cast<LONG>(fb_h));
    if (cr <= cl || cb <= ct) return false;
    glScissor(cl, fb_h - cb, cr - cl, cb - ct);
    return true;
  };

  const LONG entry_size = Read(shared.entry_size);
  const LONG clip_w = Read(shared.collapsed) ? std::min<LONG>(width_, entry_size) : width_;
  const LONG clip_h = Read(shared.collapsed) ? std::min<LONG>(height_, entry_size) : height_;
  if (set_scissor_top_down(overlay_left, overlay_top, overlay_left + clip_w, overlay_top + clip_h)) {
    const float opacity = Read(shared.collapsed) ? 1.0f : std::clamp(Read(shared.opacity), 30L, 100L) / 100.0f;
    DrawQuad(texture_, static_cast<float>(overlay_left), static_cast<float>(overlay_top),
             static_cast<float>(width_), static_cast<float>(height_), fb_w, fb_h, opacity);
  }

  if (candidate_overlay && candidates_.count && candidate_texture_) {
    const auto bounds = CandidateBounds(shared, candidates_, dpi, client);
    if (set_scissor_top_down(0, 0, fb_w, fb_h)) {
      DrawQuad(candidate_texture_, static_cast<float>(bounds.left + origin.x), static_cast<float>(bounds.top + origin.y),
               static_cast<float>(candidate_width_), static_cast<float>(candidate_height_), fb_w, fb_h, 1.0f);
    }
  }

  CURSORINFO cursor{sizeof(cursor)};
  if (!Read(shared.collapsed) && Read(shared.interactive) && GetForegroundWindow() == root_window &&
      GetCursorInfo(&cursor) && !(cursor.flags & CURSOR_SHOWING)) {
    POINT point{};
    GetCursorPos(&point);
    ScreenToClient(target_win, &point);
    const LONG kind = std::clamp(Read(shared.cursor_kind), 0L, static_cast<LONG>(kCursorCount - 1));
    if (cursor_textures_[kind]) {
      const float dim = static_cast<float>(MulDiv(kCursorSize, static_cast<int>(dpi ? dpi : 96), 96));
      const float ratio = dim / static_cast<float>(kCursorSize);
      const POINT hot = CursorHotspot(kind);
      const float draw_x = static_cast<float>(point.x) - static_cast<float>(hot.x) * ratio;
      const float draw_y = static_cast<float>(point.y) - static_cast<float>(hot.y) * ratio;
      if (set_scissor_top_down(static_cast<LONG>(std::floor(draw_x)), static_cast<LONG>(std::floor(draw_y)),
                               static_cast<LONG>(std::ceil(draw_x + dim)), static_cast<LONG>(std::ceil(draw_y + dim)))) {
        DrawQuad(cursor_textures_[kind], draw_x, draw_y, dim, dim, fb_w, fb_h, 1.0f);
      }
    }
  }

  if (legacy_pushed) {
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glPopAttrib();
  }

  restore();

  InterlockedExchange(&shared.api, kApiOpenGL);
  InterlockedIncrement(&shared.presents);
  return true;
}
}  // namespace gamemate::overlay
