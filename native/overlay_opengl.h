#pragma once

#include <windows.h>
#include <GL/gl.h>
#include <cstdint>
#include <vector>
#include "overlay_protocol.h"

namespace gamemate::overlay {
class OpenGLRenderer {
 public:
  bool Draw(HDC dc, Shared& shared);
  void Reset();

 private:
  struct Procs;
  bool EnsureInitialized(HGLRC ctx);
  bool CompileShaderProgram(bool core_profile);
  void UploadTexture(GLuint tex, const void* pixels, int width, int height, bool allocate);
  void UpdateCandidates(Shared& shared, const RECT& client, UINT dpi);
  void CaptureBackBuffer(int width, int height, Shared& shared, LONG request_id);
  void DrawQuad(GLuint tex, float x, float y, float w, float h, int fb_w, int fb_h, float opacity);

  HGLRC context_ = nullptr;
  bool use_shaders_ = false;
  bool core_profile_ = false;
  GLuint program_ = 0;
  GLuint vao_ = 0;
  GLuint vbo_ = 0;
  GLint loc_rect_ = -1;
  GLint loc_opacity_ = -1;
  GLint loc_tex_ = -1;
  GLuint texture_ = 0;
  GLuint cursor_textures_[kCursorCount]{};
  GLuint candidate_texture_ = 0;
  int width_ = 0, height_ = 0;
  LONG frame_ = -1;
  Candidates candidates_{};
  LONG candidate_frame_ = -1;
  UINT candidate_dpi_ = 0;
  int candidate_width_ = 0, candidate_height_ = 0;
  bool candidate_light_ = false;
  std::vector<unsigned char> capture_scratch_;
};
}  // namespace gamemate::overlay
