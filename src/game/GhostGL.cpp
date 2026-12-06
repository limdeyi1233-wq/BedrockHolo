#include "game/GhostGL.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <mutex>
#include <thread>

#include "game/CameraProbe.h"

namespace lamium::game::ghostgl {

namespace {

using Clock = std::chrono::steady_clock;
using SwapFn = EGLBoolean (*)(EGLDisplay, EGLSurface);
using SwapDamageFn = EGLBoolean (*)(EGLDisplay, EGLSurface, EGLint *, EGLint);

void *gOrigSwap = nullptr, *gOrigSwapDamage = nullptr; // the real functions, set before the detours can run
bool gInstalled = false;                                 // worker thread

std::mutex gMutex;
std::shared_ptr<const Mesh> gMesh;
View gView;
NightVision gNight;
std::shared_ptr<const MapImage> gMapImage;
MapView gMapView;
std::string gStatus = "3D：未启动";
std::atomic<std::int64_t> gLastDrawMs{0};
std::atomic<std::uint64_t> gFrames{0};

std::int64_t nowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

void setStatus(std::string s) {
  std::lock_guard lock(gMutex);
  gStatus = std::move(s);
}

// ---- render thread ----

constexpr const char *kMeshVs = R"(#version 300 es
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aLocal;
layout(location = 2) in vec2 aTile;
layout(location = 3) in float aShade;
layout(location = 4) in vec2 aEdge;
layout(location = 5) in vec2 aSize;
uniform mat4 uMvp;
out vec2 vLocal;
out vec2 vTile;
out float vShade;
out vec2 vEdge;
out vec2 vSize;
void main() {
  gl_Position = uMvp * vec4(aPos, 1.0);
  vLocal = aLocal;
  vTile = aTile;
  vShade = aShade;
  vEdge = aEdge;
  vSize = aSize;
}
)";

constexpr const char *kMeshFs = R"(#version 300 es
precision highp float;
uniform sampler2D uTex;
uniform vec2 uTileSize;
uniform float uOutline;
in vec2 vLocal;
in vec2 vTile;
in float vShade;
in vec2 vEdge;
in vec2 vSize;
out vec4 oColor;
void main() {
  vec2 l = clamp(vLocal, vec2(0.001), vec2(0.999));
  vec4 c = texture(uTex, vTile + l * uTileSize);
  if (c.a < 0.5) discard;
  vec3 rgb = c.rgb * vShade;
  vec2 d = min(vEdge, vSize - vEdge);
  if (uOutline > 0.5 && min(d.x, d.y) < 0.03) rgb *= 0.4;
  oColor = vec4(rgb, 1.0);
}
)";

constexpr const char *kCompVs = R"(#version 300 es
out vec2 vUv;
void main() {
  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
  vUv = p;
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

constexpr const char *kCompFs = R"(#version 300 es
precision mediump float;
uniform sampler2D uScene;
uniform float uAlpha;
in vec2 vUv;
out vec4 oColor;
void main() {
  vec4 c = texture(uScene, vUv);
  if (c.a < 0.5) discard;
  oColor = vec4(c.rgb, uAlpha);
}
)";

// Flat shapes and the minimap picture, in clip space: position, texture position, colour.
constexpr const char *k2dVs = R"(#version 300 es
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUv;
layout(location = 2) in vec4 aColor;
out vec2 vUv;
out vec4 vColor;
void main() {
  vUv = aUv;
  vColor = aColor;
  gl_Position = vec4(aPos, 0.0, 1.0);
}
)";

constexpr const char *k2dFs = R"(#version 300 es
precision highp float;
uniform sampler2D uTex;
uniform float uTextured;
in vec2 vUv;
in vec4 vColor;
out vec4 oColor;
void main() {
  if (uTextured > 0.5) {
    if (vUv.x < 0.0 || vUv.y < 0.0 || vUv.x > 1.0 || vUv.y > 1.0) {
      oColor = vec4(0.05, 0.05, 0.06, vColor.a);
      return;
    }
    vec4 t = texture(uTex, vUv);
    oColor = vec4(t.rgb, t.a * vColor.a);
    return;
  }
  oColor = vColor;
}
)";

// Night vision: a copy of the finished frame, its dark tones lifted.
constexpr const char *kNightFs = R"(#version 300 es
precision mediump float;
uniform sampler2D uFrame;
uniform float uGamma;
in vec2 vUv;
out vec4 oColor;
void main() {
  vec3 c = texture(uFrame, vUv).rgb;
  oColor = vec4(pow(max(c, vec3(0.0)), vec3(uGamma)), 1.0);
}
)";

struct GL {
  EGLContext ctx = EGL_NO_CONTEXT;
  bool failed = false;
  GLuint prog = 0, comp = 0, vao = 0, emptyVao = 0, vbo = 0, ibo = 0, atlasTex = 0;
  GLint uMvp = -1, uTex = -1, uTileSize = -1, uOutline = -1, uScene = -1, uAlpha = -1;
  GLuint prog2d = 0, night = 0, vao2d = 0, vbo2d = 0, mapTex = 0, nightTex = 0;
  GLint u2dTex = -1, u2dTextured = -1, uNightFrame = -1, uNightGamma = -1;
  int nightW = 0, nightH = 0;
  bool nightCopyFailed = false; // the frame cannot be copied (multisampled or float): brighten by blending
  const MapImage *mapImage = nullptr; // uploaded (kept alive by mapKeep)
  std::shared_ptr<const MapImage> mapKeep;
  GLuint fbo = 0, colorTex = 0, depthRb = 0;
  int fbW = 0, fbH = 0;
  const Mesh *mesh = nullptr; // uploaded (kept alive by meshKeep)
  std::shared_ptr<const Mesh> meshKeep;
  const Atlas *atlas = nullptr;
  std::shared_ptr<const Atlas> atlasKeep;
};
GL gGL;

GLuint compile(GLenum type, const char *src, std::string &err) {
  GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &src, nullptr);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[512] = {};
    glGetShaderInfoLog(s, sizeof(log) - 1, nullptr, log);
    err = log;
    glDeleteShader(s);
    return 0;
  }
  return s;
}

GLuint link(const char *vs, const char *fs, std::string &err) {
  GLuint v = compile(GL_VERTEX_SHADER, vs, err);
  if (!v) return 0;
  GLuint f = compile(GL_FRAGMENT_SHADER, fs, err);
  if (!f) {
    glDeleteShader(v);
    return 0;
  }
  GLuint p = glCreateProgram();
  glAttachShader(p, v);
  glAttachShader(p, f);
  glLinkProgram(p);
  glDeleteShader(v);
  glDeleteShader(f);
  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[512] = {};
    glGetProgramInfoLog(p, sizeof(log) - 1, nullptr, log);
    err = log;
    glDeleteProgram(p);
    return 0;
  }
  return p;
}

bool initGL() {
  std::string err;
  gGL.prog = link(kMeshVs, kMeshFs, err);
  if (gGL.prog) gGL.comp = link(kCompVs, kCompFs, err);
  if (gGL.comp) gGL.prog2d = link(k2dVs, k2dFs, err);
  if (gGL.prog2d) gGL.night = link(kCompVs, kNightFs, err);
  if (!gGL.prog || !gGL.comp || !gGL.prog2d || !gGL.night) {
    setStatus("3D：着色器出错 " + err.substr(0, 120));
    return false;
  }
  gGL.uMvp = glGetUniformLocation(gGL.prog, "uMvp");
  gGL.uTex = glGetUniformLocation(gGL.prog, "uTex");
  gGL.uTileSize = glGetUniformLocation(gGL.prog, "uTileSize");
  gGL.uOutline = glGetUniformLocation(gGL.prog, "uOutline");
  gGL.uScene = glGetUniformLocation(gGL.comp, "uScene");
  gGL.uAlpha = glGetUniformLocation(gGL.comp, "uAlpha");
  glGenVertexArrays(1, &gGL.vao);
  glGenVertexArrays(1, &gGL.emptyVao);
  glGenBuffers(1, &gGL.vbo);
  glGenBuffers(1, &gGL.ibo);
  glBindVertexArray(gGL.vao);
  glBindBuffer(GL_ARRAY_BUFFER, gGL.vbo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gGL.ibo);
  const auto stride = GLsizei(sizeof(Vertex));
  auto attr = [&](GLuint i, GLint n, std::size_t off) {
    glEnableVertexAttribArray(i);
    glVertexAttribPointer(i, n, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void *>(off));
  };
  attr(0, 3, offsetof(Vertex, pos));
  attr(1, 2, offsetof(Vertex, local));
  attr(2, 2, offsetof(Vertex, tile));
  attr(3, 1, offsetof(Vertex, shade));
  attr(4, 2, offsetof(Vertex, edge));
  attr(5, 2, offsetof(Vertex, size));
  glGenTextures(1, &gGL.atlasTex);

  gGL.u2dTex = glGetUniformLocation(gGL.prog2d, "uTex");
  gGL.u2dTextured = glGetUniformLocation(gGL.prog2d, "uTextured");
  gGL.uNightFrame = glGetUniformLocation(gGL.night, "uFrame");
  gGL.uNightGamma = glGetUniformLocation(gGL.night, "uGamma");
  glGenVertexArrays(1, &gGL.vao2d);
  glGenBuffers(1, &gGL.vbo2d);
  glBindVertexArray(gGL.vao2d);
  glBindBuffer(GL_ARRAY_BUFFER, gGL.vbo2d);
  constexpr GLsizei k2dStride = 8 * sizeof(float);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, k2dStride, nullptr);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, k2dStride, reinterpret_cast<const void *>(2 * sizeof(float)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, k2dStride, reinterpret_cast<const void *>(4 * sizeof(float)));
  glGenTextures(1, &gGL.mapTex);
  glGenTextures(1, &gGL.nightTex);
  return true;
}

bool ensureTarget(int w, int h) {
  if (gGL.fbo && gGL.fbW == w && gGL.fbH == h) return true;
  if (!gGL.fbo) {
    glGenFramebuffers(1, &gGL.fbo);
    glGenTextures(1, &gGL.colorTex);
    glGenRenderbuffers(1, &gGL.depthRb);
  }
  glBindTexture(GL_TEXTURE_2D, gGL.colorTex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindRenderbuffer(GL_RENDERBUFFER, gGL.depthRb);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
  glBindFramebuffer(GL_FRAMEBUFFER, gGL.fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gGL.colorTex, 0);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, gGL.depthRb);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
    setStatus("3D：离屏缓冲不可用");
    return false;
  }
  gGL.fbW = w;
  gGL.fbH = h;
  return true;
}

/** Everything the drawing below changes, put back afterwards: the game caches its own GL state. */
struct SavedState {
  GLint program, vao, arrayBuf, activeTex, tex0, sampler0, drawFbo, readFbo, rbo, viewport[4];
  GLint blendSrcRgb, blendDstRgb, blendSrcA, blendDstA, blendEqRgb, blendEqA, depthFunc, unpackAlign, unpackBuf,
      unpackRow, unpackSkipPx, unpackSkipRows;
  GLboolean blend, depthTest, cull, scissor, stencil, dither, polyOffset, alphaCoverage, rasterDiscard, depthMask,
      colorMask[4];
  GLfloat clearColor[4], clearDepth;

  void save() {
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &arrayBuf);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTex);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex0);
    glGetIntegerv(GL_SAMPLER_BINDING, &sampler0);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFbo);
    glGetIntegerv(GL_RENDERBUFFER_BINDING, &rbo);
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_BLEND_SRC_RGB, &blendSrcRgb);
    glGetIntegerv(GL_BLEND_DST_RGB, &blendDstRgb);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &blendSrcA);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &blendDstA);
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &blendEqRgb);
    glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &blendEqA);
    glGetIntegerv(GL_DEPTH_FUNC, &depthFunc);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &unpackAlign);
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpackBuf);
    glGetIntegerv(GL_UNPACK_ROW_LENGTH, &unpackRow);
    glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &unpackSkipPx);
    glGetIntegerv(GL_UNPACK_SKIP_ROWS, &unpackSkipRows);
    blend = glIsEnabled(GL_BLEND);
    depthTest = glIsEnabled(GL_DEPTH_TEST);
    cull = glIsEnabled(GL_CULL_FACE);
    scissor = glIsEnabled(GL_SCISSOR_TEST);
    stencil = glIsEnabled(GL_STENCIL_TEST);
    dither = glIsEnabled(GL_DITHER);
    polyOffset = glIsEnabled(GL_POLYGON_OFFSET_FILL);
    alphaCoverage = glIsEnabled(GL_SAMPLE_ALPHA_TO_COVERAGE);
    rasterDiscard = glIsEnabled(GL_RASTERIZER_DISCARD);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
    glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);
    glGetFloatv(GL_COLOR_CLEAR_VALUE, clearColor);
    glGetFloatv(GL_DEPTH_CLEAR_VALUE, &clearDepth);
  }

  static void set(GLenum cap, GLboolean on) { on ? glEnable(cap) : glDisable(cap); }

  void restore() const {
    glUseProgram(GLuint(program));
    glBindVertexArray(GLuint(vao));
    glBindBuffer(GL_ARRAY_BUFFER, GLuint(arrayBuf));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, GLuint(tex0));
    glBindSampler(0, GLuint(sampler0));
    glActiveTexture(GLenum(activeTex));
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, GLuint(drawFbo));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(readFbo));
    glBindRenderbuffer(GL_RENDERBUFFER, GLuint(rbo));
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    glBlendFuncSeparate(GLenum(blendSrcRgb), GLenum(blendDstRgb), GLenum(blendSrcA), GLenum(blendDstA));
    glBlendEquationSeparate(GLenum(blendEqRgb), GLenum(blendEqA));
    glDepthFunc(GLenum(depthFunc));
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, GLuint(unpackBuf));
    glPixelStorei(GL_UNPACK_ALIGNMENT, unpackAlign);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, unpackRow);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, unpackSkipPx);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, unpackSkipRows);
    set(GL_BLEND, blend);
    set(GL_DEPTH_TEST, depthTest);
    set(GL_CULL_FACE, cull);
    set(GL_SCISSOR_TEST, scissor);
    set(GL_STENCIL_TEST, stencil);
    set(GL_DITHER, dither);
    set(GL_POLYGON_OFFSET_FILL, polyOffset);
    set(GL_SAMPLE_ALPHA_TO_COVERAGE, alphaCoverage);
    set(GL_RASTERIZER_DISCARD, rasterDiscard);
    glDepthMask(depthMask);
    glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
    glClearColor(clearColor[0], clearColor[1], clearColor[2], clearColor[3]);
    glClearDepthf(clearDepth);
  }
};

/** Column-major matrix from the camera, the same projection as the overlay's (render::Projector). */
struct Used { // what the last frame was drawn with, for the debug text
  double fovDeg = 0, aspect = 0;
  const char *aspectFrom = "";
};
Used gUsed;

bool cameraMatrix(const CameraState &cam, const View &view, const double origin[3], int w, int h, float out[16]) {
  const double flip = view.flipForward ? -1.0 : 1.0;
  double f[3] = {cam.forward[0] * flip, cam.forward[1] * flip, cam.forward[2] * flip};
  double fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
  if (fl < 1e-9) return false;
  for (double &v : f) v /= fl;
  double r[3] = {-f[2], 0, f[0]}; // forward x world up
  double rl = std::sqrt(r[0] * r[0] + r[2] * r[2]);
  if (rl < 1e-9) {
    r[0] = cam.right[0], r[1] = cam.right[1], r[2] = cam.right[2];
    rl = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    if (rl < 1e-9) return false;
  }
  for (double &v : r) v /= rl;
  const double u[3] = {r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
  constexpr double kPi = 3.14159265358979323846;
  double fov;
  bool horizontal = false;
  if (view.gameFov && cam.fov > 0) {
    fov = cam.fov > 3.2f ? cam.fov * kPi / 180.0 : cam.fov;
  } else {
    fov = view.fovY * kPi / 180.0;
    horizontal = view.fovHorizontal;
  }
  fov = std::clamp(fov, 0.02, 3.12);
  // The overlay's aspect, which its outlines line up with; the surface's as a fallback.
  const bool overlayAspect = view.overlayW > 0 && view.overlayH > 0;
  const double aspect = overlayAspect ? double(view.overlayW) / view.overlayH : double(w) / h,
               t = 1.0 / std::tan(fov / 2);
  gUsed = {fov * 180.0 / kPi, aspect, overlayAspect ? "界面" : "画面"};
  const double fx = horizontal ? t : t / aspect, fy = horizontal ? t * aspect : t;
  constexpr double n = 0.05, far = 600.0;
  const double A = (far + n) / (far - n), B = -2 * far * n / (far - n);
  const double e[3] = {cam.position[0] - origin[0], cam.position[1] - origin[1], cam.position[2] - origin[2]};
  auto dotE = [&](const double a[3]) { return a[0] * e[0] + a[1] * e[1] + a[2] * e[2]; };
  const double rows[4][4] = {
      {fx * r[0], fx * r[1], fx * r[2], -fx * dotE(r)},
      {fy * u[0], fy * u[1], fy * u[2], -fy * dotE(u)},
      {A * f[0], A * f[1], A * f[2], -A * dotE(f) + B},
      {f[0], f[1], f[2], -dotE(f)},
  };
  for (int c = 0; c < 4; c++)
    for (int rr = 0; rr < 4; rr++) out[c * 4 + rr] = float(rows[rr][c]);
  return true;
}

bool render(const Mesh &mesh, const std::shared_ptr<const Mesh> &meshPtr, const View &view, const CameraState &cam,
            int w, int h) {
  if (gGL.mesh != &mesh) {
    glBindVertexArray(gGL.vao);
    glBindBuffer(GL_ARRAY_BUFFER, gGL.vbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(mesh.vertices.size() * sizeof(Vertex)), mesh.vertices.data(),
                 GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gGL.ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(mesh.indices.size() * sizeof(std::uint32_t)),
                 mesh.indices.data(), GL_STATIC_DRAW);
    gGL.mesh = &mesh;
    gGL.meshKeep = meshPtr;
  }
  if (gGL.atlas != mesh.atlas.get()) {
    const auto &a = *mesh.atlas;
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glBindTexture(GL_TEXTURE_2D, gGL.atlasTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, a.width, a.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, a.rgba.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gGL.atlas = mesh.atlas.get();
    gGL.atlasKeep = mesh.atlas;
  }
  float mvp[16];
  if (!cameraMatrix(cam, view, mesh.origin, w, h, mvp)) return false;
  if (!ensureTarget(w, h)) return false;

  // The blocks, nearest surface only, into our own buffer.
  glBindFramebuffer(GL_FRAMEBUFFER, gGL.fbo);
  glViewport(0, 0, w, h);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_CULL_FACE);
  glDisable(GL_DITHER);
  glDisable(GL_POLYGON_OFFSET_FILL);
  glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
  glDisable(GL_RASTERIZER_DISCARD);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glDepthMask(GL_TRUE);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glClearColor(0, 0, 0, 0);
  glClearDepthf(1);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glUseProgram(gGL.prog);
  glUniformMatrix4fv(gGL.uMvp, 1, GL_FALSE, mvp);
  glUniform1i(gGL.uTex, 0);
  const auto &a = *mesh.atlas;
  glUniform2f(gGL.uTileSize, float(a.tile) / float(a.width), float(a.tile) / float(a.height));
  glUniform1f(gGL.uOutline, view.outlines ? 1.0f : 0.0f);
  glActiveTexture(GL_TEXTURE0);
  glBindSampler(0, 0);
  glBindTexture(GL_TEXTURE_2D, gGL.atlasTex);
  glBindVertexArray(gGL.vao);
  glDrawElements(GL_TRIANGLES, GLsizei(mesh.indices.size()), GL_UNSIGNED_INT, nullptr);

  // Then over the finished frame, see-through.
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, w, h);
  glDisable(GL_DEPTH_TEST);
  glDepthMask(GL_FALSE);
  glEnable(GL_BLEND);
  glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
  glUseProgram(gGL.comp);
  glUniform1i(gGL.uScene, 0);
  glUniform1f(gGL.uAlpha, std::clamp(view.alpha, 0.1f, 1.0f));
  glBindTexture(GL_TEXTURE_2D, gGL.colorTex);
  glBindVertexArray(gGL.emptyVao);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  return true;
}

/** Common state for the flat passes below: no depth, stencil, culling or scissor, all colour channels. */
void flatState(int w, int h) {
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, w, h);
  glDisable(GL_DEPTH_TEST);
  glDepthMask(GL_FALSE);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_CULL_FACE);
  glDisable(GL_DITHER);
  glDisable(GL_POLYGON_OFFSET_FILL);
  glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
  glDisable(GL_RASTERIZER_DISCARD);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glActiveTexture(GL_TEXTURE0);
  glBindSampler(0, 0);
}

/** Triangles for the 2D program: x, y in pixels from the top-left, u, v, colour. */
struct Shapes {
  int w = 1, h = 1;
  std::vector<float> v;

  void vertex(float x, float y, float s, float t, std::uint32_t c) {
    v.insert(v.end(), {x / float(w) * 2 - 1, 1 - y / float(h) * 2, s, t, float((c >> 16) & 255) / 255.0f,
                       float((c >> 8) & 255) / 255.0f, float(c & 255) / 255.0f, float(c >> 24) / 255.0f});
  }
  void triangle(float x0, float y0, float x1, float y1, float x2, float y2, std::uint32_t c) {
    vertex(x0, y0, 0, 0, c);
    vertex(x1, y1, 0, 0, c);
    vertex(x2, y2, 0, 0, c);
  }
  void quad(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, std::uint32_t c) {
    triangle(x0, y0, x1, y1, x2, y2, c);
    triangle(x0, y0, x2, y2, x3, y3, c);
  }
  void rect(float x0, float y0, float x1, float y1, std::uint32_t c) { quad(x0, y0, x1, y0, x1, y1, x0, y1, c); }
  /** A thick segment. */
  void line(float x0, float y0, float x1, float y1, float width, std::uint32_t c) {
    const float dx = x1 - x0, dy = y1 - y0, l = std::sqrt(dx * dx + dy * dy);
    if (l < 1e-3f) return;
    const float nx = -dy / l * width / 2, ny = dx / l * width / 2;
    quad(x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, x0 - nx, y0 - ny, c);
  }
  void draw(bool textured) {
    if (v.empty()) return;
    glBindVertexArray(gGL.vao2d);
    glBindBuffer(GL_ARRAY_BUFFER, gGL.vbo2d);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(v.size() * sizeof(float)), v.data(), GL_STREAM_DRAW);
    glUniform1f(gGL.u2dTextured, textured ? 1.0f : 0.0f);
    glDrawArrays(GL_TRIANGLES, 0, GLsizei(v.size() / 8));
    v.clear();
  }
};

/** Lifts the dark tones of what is on screen now. */
void drawNightVision(const NightVision &nv, int w, int h) {
  const float k = std::clamp(nv.strength, 0.0f, 1.0f);
  flatState(w, h);
  if (!gGL.nightCopyFailed) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, gGL.nightTex);
    while (glGetError() != GL_NO_ERROR) {
    }
    if (gGL.nightW != w || gGL.nightH != h) {
      glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 0, 0, w, h, 0);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      gGL.nightW = w;
      gGL.nightH = h;
    } else {
      glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
    }
    if (glGetError() != GL_NO_ERROR) {
      gGL.nightCopyFailed = true;
      setStatus("夜视：画面复制不了，改用简单提亮");
    } else {
      glDisable(GL_BLEND);
      glUseProgram(gGL.night);
      glUniform1i(gGL.uNightFrame, 0);
      glUniform1f(gGL.uNightGamma, 1.0f / (1.0f + 3.0f * k)); // 1 .. 1/4
      glBindVertexArray(gGL.emptyVao);
      glDrawArrays(GL_TRIANGLES, 0, 3);
      return;
    }
  }
  // Without a copy: double the colour, then lift what is left of the dark (screen blend).
  glUseProgram(gGL.prog2d);
  glEnable(GL_BLEND);
  glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
  Shapes sh{w, h, {}};
  const auto grey = [](float f) {
    const auto c = std::uint32_t(std::clamp(f, 0.0f, 1.0f) * 255.0f);
    return 0xFF000000u | c << 16 | c << 8 | c;
  };
  glBlendFuncSeparate(GL_DST_COLOR, GL_ONE, GL_ZERO, GL_ONE); // dst * (1 + k)
  sh.rect(0, 0, float(w), float(h), grey(k));
  sh.draw(false);
  glBlendFuncSeparate(GL_ONE_MINUS_DST_COLOR, GL_ONE, GL_ZERO, GL_ONE); // dst + s (1 - dst)
  sh.rect(0, 0, float(w), float(h), grey(0.12f * k));
  sh.draw(false);
}

/** The minimap, its frame, the marks on it and the player's arrow, over everything else. */
void drawMinimap(const MapImage &img, const std::shared_ptr<const MapImage> &imgPtr, const MapView &mv,
                 const CameraState &cam, int w, int h) {
  if (gGL.mapImage != &img) {
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gGL.mapTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, img.width, img.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, img.rgba.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gGL.mapImage = &img;
    gGL.mapKeep = imgPtr;
  }
  const float sx = mv.overlayW > 0 ? float(w) / mv.overlayW : 1.0f, sy = mv.overlayH > 0 ? float(h) / mv.overlayH : 1.0f;
  const float x0 = mv.x * sx, y0 = mv.y * sy, side = mv.size * std::min(sx, sy);
  const float half = side / 2, cx = x0 + half, cy = y0 + half, px = side / 200.0f; // px: one "unit" of the marks
  // Map directions: F points up on the map, R right. Looking north (-z), east (+x) is on the right.
  double fx = cam.forward[0], fz = cam.forward[2];
  const double fl = std::sqrt(fx * fx + fz * fz);
  if (fl > 1e-6) {
    fx /= fl;
    fz /= fl;
  } else {
    fx = 0;
    fz = -1;
  }
  const double Fx = mv.rotate ? fx : 0.0, Fz = mv.rotate ? fz : -1.0, Rx = -Fz, Rz = Fx;
  const double pxw = cam.position[0], pzw = cam.position[2], range = std::max(4.0f, mv.range);
  // Screen offset (u right, v up, -1..1) -> texture position.
  auto texAt = [&](double u, double v, float &s, float &t) {
    const double wx = pxw + range * (u * Rx + v * Fx), wz = pzw + range * (u * Rz + v * Fz);
    s = float((wx - img.minX) / img.width);
    t = float((wz - img.minZ) / img.height);
  };
  // World -> screen, and whether it is inside the square.
  auto toScreen = [&](double wx, double wz, float &x, float &y) {
    const double dx = wx - pxw, dz = wz - pzw;
    double u = (dx * Rx + dz * Rz) / range, v = (dx * Fx + dz * Fz) / range;
    const double m = std::max(std::abs(u), std::abs(v));
    const bool inside = m <= 1.0;
    if (!inside) {
      u /= m;
      v /= m;
    }
    x = cx + float(u) * half * 0.94f;
    y = cy - float(v) * half * 0.94f;
    return inside;
  };

  flatState(w, h);
  glUseProgram(gGL.prog2d);
  glUniform1i(gGL.u2dTex, 0);
  glEnable(GL_BLEND);
  glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
  glBindTexture(GL_TEXTURE_2D, gGL.mapTex);
  Shapes sh{w, h, {}};

  // Frame behind the picture.
  const float b = 3 * px;
  sh.rect(x0 - b, y0 - b, x0 + side + b, y0 + side + b, 0xD0202428);
  sh.draw(false);
  // The picture: one quad, its corners mapped into the world.
  float s[4], t[4];
  texAt(-1, 1, s[0], t[0]);
  texAt(1, 1, s[1], t[1]);
  texAt(1, -1, s[2], t[2]);
  texAt(-1, -1, s[3], t[3]);
  const float X[4] = {x0, x0 + side, x0 + side, x0}, Y[4] = {y0, y0, y0 + side, y0 + side};
  for (int i : {0, 1, 2, 0, 2, 3}) sh.vertex(X[i], Y[i], s[i], t[i], 0xF0FFFFFF);
  sh.draw(true);

  // North on the frame.
  {
    float nx, ny;
    toScreen(pxw, pzw - range * 4, nx, ny);
    const float dx = nx - cx, dy = ny - cy, l = std::max(1e-3f, std::sqrt(dx * dx + dy * dy));
    const float ux = dx / l, uy = dy / l;
    const float m = std::max(std::abs(ux), std::abs(uy));
    const float ex = cx + ux / m * (half + b), ey = cy + uy / m * (half + b); // on the frame
    sh.triangle(ex + ux * 7 * px, ey + uy * 7 * px, ex - uy * 6 * px, ey + ux * 6 * px, ex + uy * 6 * px,
                ey - ux * 6 * px, 0xFFFF4040);
  }
  // Marks: waypoints as diamonds (on the edge when farther), death points as crosses.
  for (const auto &mk : mv.marks) {
    float x, y;
    const bool inside = toScreen(mk.x, mk.z, x, y);
    const float r = (inside ? 6.0f : 4.5f) * px;
    if (mk.cross) {
      sh.line(x - r, y - r, x + r, y + r, 3.5f * px, 0xFF000000);
      sh.line(x - r, y + r, x + r, y - r, 3.5f * px, 0xFF000000);
      sh.line(x - r, y - r, x + r, y + r, 2.0f * px, mk.color);
      sh.line(x - r, y + r, x + r, y - r, 2.0f * px, mk.color);
    } else {
      const float o = r + 1.5f * px;
      sh.quad(x, y - o, x + o, y, x, y + o, x - o, y, 0xFF000000);
      sh.quad(x, y - r, x + r, y, x, y + r, x - r, y, mk.color);
    }
  }
  // The player: an arrow in the view direction.
  {
    double ax = 0, ay = -1; // screen direction, y down
    if (!mv.rotate) {
      ax = fx * Rx + fz * Rz;
      ay = -(fx * Fx + fz * Fz);
    }
    const float ux = float(ax), uy = float(ay), nx = -uy, ny = ux, a = 9 * px;
    const float tipx = cx + ux * a, tipy = cy + uy * a, backx = cx - ux * a * 0.6f, backy = cy - uy * a * 0.6f;
    const float lx = cx - ux * a * 0.9f + nx * a * 0.75f, ly = cy - uy * a * 0.9f + ny * a * 0.75f;
    const float rx = cx - ux * a * 0.9f - nx * a * 0.75f, ry = cy - uy * a * 0.9f - ny * a * 0.75f;
    const float g = 1.6f * px;
    sh.triangle(tipx + ux * g, tipy + uy * g, lx - ux * g + nx * g, ly - uy * g + ny * g, backx - ux * g,
                backy - uy * g, 0xFF000000);
    sh.triangle(tipx + ux * g, tipy + uy * g, backx - ux * g, backy - uy * g, rx - ux * g - nx * g,
                ry - uy * g - ny * g, 0xFF000000);
    sh.triangle(tipx, tipy, lx, ly, backx, backy, 0xFFFFFFFF);
    sh.triangle(tipx, tipy, backx, backy, rx, ry, 0xFFE8E8E8);
  }
  sh.draw(false);
}

thread_local bool tInSwap = false;

void drawFrame(EGLDisplay dpy, EGLSurface surf) {
  if (tInSwap) return; // one swap calling the other
  std::shared_ptr<const Mesh> mesh;
  View view;
  NightVision night;
  std::shared_ptr<const MapImage> mapImage;
  MapView mapView;
  {
    std::lock_guard lock(gMutex);
    mesh = gMesh;
    view = gView;
    night = gNight;
    mapImage = gMapImage;
    mapView = gMapView;
  }
  const bool wantMesh = mesh && !mesh->indices.empty() && mesh->atlas && !mesh->atlas->rgba.empty();
  const bool wantNight = night.on && night.strength > 0.01f;
  const bool wantMap = mapImage && mapImage->width > 0 && mapImage->height > 0 &&
                       mapImage->rgba.size() == std::size_t(mapImage->width) * std::size_t(mapImage->height) * 4 &&
                       mapView.size > 0;
  if (!wantMesh && !wantNight && !wantMap) return;
  const auto latest = cameraFramesAgo(0);
  if (!latest.valid) return;
  // Menus: the world is not drawn and its camera stops changing (the last one stays valid).
  static std::uint64_t lastCamFrame = 0;
  static Clock::time_point lastCamChange{};
  const auto now = Clock::now();
  if (latest.frame != lastCamFrame) {
    lastCamFrame = latest.frame;
    lastCamChange = now;
  }
  if (now - lastCamChange > std::chrono::milliseconds(300)) return;
  const EGLContext ctx = eglGetCurrentContext();
  if (ctx == EGL_NO_CONTEXT) return;
  EGLint w = 0, h = 0;
  if (!eglQuerySurface(dpy, surf, EGL_WIDTH, &w) || !eglQuerySurface(dpy, surf, EGL_HEIGHT, &h) || w <= 0 || h <= 0)
    return;
  if (ctx != gGL.ctx) { // a new context: the old objects went with the old one
    gGL = GL{};
    gGL.ctx = ctx;
  }
  if (gGL.failed) return;
  while (glGetError() != GL_NO_ERROR) {
  }
  SavedState saved;
  saved.save();
  bool ok = gGL.prog || initGL();
  if (!ok) gGL.failed = true;
  bool drewMesh = false;
  if (ok && wantNight) drawNightVision(night, w, h);
  if (ok && wantMesh) {
    const auto cam = view.lagFrames ? cameraFramesAgo(view.lagFrames) : latest;
    drewMesh = cam.valid && render(*mesh, mesh, view, cam, w, h);
  }
  if (ok && wantMap) drawMinimap(*mapImage, mapImage, mapView, latest, w, h);
  saved.restore();
  if (!ok) return;
  if (drewMesh) gLastDrawMs = nowMs();
  if (gFrames.fetch_add(1) % 30 == 0) {
    char buf[400];
    if (drewMesh)
      std::snprintf(buf, sizeof(buf),
                    "3D：正在绘制 画面 %d×%d 界面 %.0f×%.0f 游戏视口 %d×%d FOV %.1f° 宽高比 %.3f（%s，游戏 %.3f） 延迟 %d 帧",
                    w, h, double(view.overlayW), double(view.overlayH), saved.viewport[2], saved.viewport[3],
                    gUsed.fovDeg, gUsed.aspect, gUsed.aspectFrom, double(latest.aspect), view.lagFrames);
    else
      std::snprintf(buf, sizeof(buf), "3D：画面 %d×%d%s%s", w, h, wantNight ? (gGL.nightCopyFailed ? " 夜视（简单提亮）" : " 夜视") : "",
                    wantMap ? " 小地图" : "");
    setStatus(buf);
  }
}

EGLBoolean swapDetour(EGLDisplay dpy, EGLSurface surf) {
  void *orig = __atomic_load_n(&gOrigSwap, __ATOMIC_ACQUIRE);
  drawFrame(dpy, surf);
  tInSwap = true;
  const auto r = reinterpret_cast<SwapFn>(orig)(dpy, surf);
  tInSwap = false;
  return r;
}

EGLBoolean swapDamageDetour(EGLDisplay dpy, EGLSurface surf, EGLint *rects, EGLint n) {
  void *orig = __atomic_load_n(&gOrigSwapDamage, __ATOMIC_ACQUIRE);
  drawFrame(dpy, surf);
  tInSwap = true;
  const auto r = reinterpret_cast<SwapDamageFn>(orig)(dpy, surf, rects, n);
  tInSwap = false;
  return r;
}

} // namespace

namespace {

struct Found {
  std::uintptr_t bias = 0;
  const ElfW(Phdr) *phdr = nullptr;
  int phnum = 0;
};

int findGame(dl_phdr_info *info, std::size_t, void *data) {
  if (!info->dlpi_name || !std::string_view(info->dlpi_name).ends_with("libminecraftpe.so")) return 0;
  auto *f = static_cast<Found *>(data);
  f->bias = info->dlpi_addr;
  f->phdr = info->dlpi_phdr;
  f->phnum = info->dlpi_phnum;
  return 1;
}

/**
 * Points the game library's import slots (PLT GOT) for `name` at `detour`: no code is changed, the game's own
 * calls go through the slot. The slot's old value goes to *original first. Returns how many slots changed.
 */
int patchImport(const Found &f, const char *name, void *detour, void **original) {
  const ElfW(Dyn) *dyn = nullptr;
  for (int i = 0; i < f.phnum; i++)
    if (f.phdr[i].p_type == PT_DYNAMIC) dyn = reinterpret_cast<const ElfW(Dyn) *>(f.bias + f.phdr[i].p_vaddr);
  if (!dyn) return 0;
  std::uintptr_t jmprel = 0, symtab = 0, strtab = 0;
  std::size_t pltSize = 0;
  for (auto *d = dyn; d->d_tag != DT_NULL; d++) {
    switch (d->d_tag) {
    case DT_JMPREL: jmprel = d->d_un.d_ptr; break;
    case DT_PLTRELSZ: pltSize = d->d_un.d_val; break;
    case DT_SYMTAB: symtab = d->d_un.d_ptr; break;
    case DT_STRTAB: strtab = d->d_un.d_ptr; break;
    default: break;
    }
  }
  if (!jmprel || !symtab || !strtab || !pltSize) return 0;
  // Android's linker leaves these as link-time addresses.
  auto fix = [&](std::uintptr_t a) { return a < f.bias ? a + f.bias : a; };
  const auto *rel = reinterpret_cast<const ElfW(Rela) *>(fix(jmprel));
  const auto *syms = reinterpret_cast<const ElfW(Sym) *>(fix(symtab));
  const char *strs = reinterpret_cast<const char *>(fix(strtab));
  const std::size_t page = std::size_t(sysconf(_SC_PAGESIZE));
  int patched = 0;
  for (std::size_t i = 0; i < pltSize / sizeof(ElfW(Rela)); i++) {
#if defined(__aarch64__)
    constexpr auto kJumpSlot = R_AARCH64_JUMP_SLOT;
#else
    constexpr auto kJumpSlot = R_X86_64_JUMP_SLOT; // host tests
#endif
    if (ELF64_R_TYPE(rel[i].r_info) != kJumpSlot) continue;
    if (std::strcmp(strs + syms[ELF64_R_SYM(rel[i].r_info)].st_name, name) != 0) continue;
    auto **slot = reinterpret_cast<void **>(f.bias + rel[i].r_offset);
    const auto pageStart = reinterpret_cast<std::uintptr_t>(slot) & ~(page - 1);
    if (mprotect(reinterpret_cast<void *>(pageStart), page, PROT_READ | PROT_WRITE) != 0) continue;
    if (!__atomic_load_n(original, __ATOMIC_ACQUIRE)) __atomic_store_n(original, *slot, __ATOMIC_RELEASE);
    __atomic_store_n(slot, detour, __ATOMIC_RELEASE);
    mprotect(reinterpret_cast<void *>(pageStart), page, PROT_READ);
    patched++;
  }
  return patched;
}

} // namespace

bool install(std::string &status) {
  if (gInstalled) return true;
  Found f;
  dl_iterate_phdr(&findGame, &f);
  if (!f.phdr) {
    status = "3D：没找到游戏库";
    return false;
  }
  gInstalled = true;
  const int n = patchImport(f, "eglSwapBuffers", reinterpret_cast<void *>(&swapDetour), &gOrigSwap) +
                patchImport(f, "eglSwapBuffersWithDamageKHR", reinterpret_cast<void *>(&swapDamageDetour),
                            &gOrigSwapDamage);
  status = n ? "3D：已接上，等待画面" : "3D：游戏不经过 eglSwapBuffers，用不了";
  setStatus(status);
  return true;
}

void setScene(std::shared_ptr<const Mesh> mesh, const View &view) {
  std::lock_guard lock(gMutex);
  gMesh = std::move(mesh);
  gView = view;
}

void setNightVision(const NightVision &nv) {
  std::lock_guard lock(gMutex);
  gNight = nv;
}

void setMinimap(std::shared_ptr<const MapImage> image, const MapView &view) {
  std::lock_guard lock(gMutex);
  gMapImage = std::move(image);
  gMapView = view;
}

std::uint64_t frames() { return gFrames.load(); }

bool active() { return gInstalled && nowMs() - gLastDrawMs.load() < 1000; }

std::string status() {
  std::lock_guard lock(gMutex);
  return gStatus + "  帧 " + std::to_string(gFrames.load());
}

} // namespace lamium::game::ghostgl
