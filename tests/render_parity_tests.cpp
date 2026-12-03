// Real OpenGL 2.1 parity and renderer submission benchmark. This intentionally
// isolates mesh submission from UI, shadows and post-processing. Timings
// include glFinish and FFI/driver work; CSV stdout is consumed by release
// reports.
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include "src/core/scene_tools.h"
#include "src/core/mesh_modeling.h"
#include <SDL.h>
#include <SDL_opengl.h>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
struct TestImage {
  int width = 2, height = 2;
  std::vector<unsigned char> image = {255, 0, 0,   255, 0,   255, 0,   255,
                                      0,   0, 255, 255, 255, 255, 255, 255};
};
static TestImage DecodeMaterialImage(const StudioMaterial &) {
  return TestImage();
}
static void AppendConsole(const std::string &text) { std::cerr << text; }
struct ShadowStub {
  void Material(bool, float, float) {}
};
static ShadowStub g_SceneShadows;
#define LUNORYX_RENDER_PARITY_TEST
static bool FailTextureUpload=false;
static bool ExpectTightUpload=false;
static GLuint LastTexture=0;
static void TestGenTextures(GLsizei count,GLuint* textures){glGenTextures(count,textures);if(count)LastTexture=textures[0];}
static void TestTexImage2D(GLenum target,GLint level,GLint internal,GLsizei width,GLsizei height,GLint border,GLenum format,GLenum type,const void* data){
  if(ExpectTightUpload){
    GLint alignment=0,rowLength=0,skipRows=0,skipPixels=0;
    glGetIntegerv(GL_UNPACK_ALIGNMENT,&alignment);glGetIntegerv(GL_UNPACK_ROW_LENGTH,&rowLength);
    glGetIntegerv(GL_UNPACK_SKIP_ROWS,&skipRows);glGetIntegerv(GL_UNPACK_SKIP_PIXELS,&skipPixels);
    assert(alignment==1 && rowLength==0 && skipRows==0 && skipPixels==0);
  }
  if(FailTextureUpload){FailTextureUpload=false;throw std::bad_alloc();}
  glTexImage2D(target,level,internal,width,height,border,format,type,data);
}
#define glGenTextures TestGenTextures
#define glTexImage2D TestTexImage2D
#include "src/render/material_render.h"
#undef glGenTextures
#undef glTexImage2D
#include "render_cache_regressions.h"

static void Draw(const GameObject &object, bool cached, bool depthOnly = false) {
  BeginStudioRenderFrame();
  glViewport(0, 0, 256, 256);
  glClearColor(.1f, .2f, .3f, 1);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glEnable(GL_DEPTH_TEST);
  glMatrixMode(GL_PROJECTION);
  glLoadIdentity();
  glOrtho(-1.3, 1.3, -1.3, 1.3, -10, 10);
  glMatrixMode(GL_MODELVIEW);
  glLoadIdentity();
  glRotatef(30, 1, 0, 0);
  glRotatef(20, 0, 1, 0);
  if (cached)
    RenderLitMesh(object, depthOnly);
  else
    RenderLitMeshLegacy(object, depthOnly);
  glFinish();
  EndStudioRenderFrame();
  assert(glGetError() == GL_NO_ERROR);
}
static std::vector<unsigned char> Pixels() {
  std::vector<unsigned char> result(256 * 256 * 4);
  glReadPixels(0, 0, 256, 256, GL_RGBA, GL_UNSIGNED_BYTE, result.data());
  return result;
}
static void RequireParity(const std::vector<unsigned char> &expected,
                          const std::vector<unsigned char> &actual) {
  assert(expected.size() == actual.size());
  int maximum = 0;
  for (size_t i = 0; i < expected.size(); ++i)
    maximum = std::max(maximum, std::abs(int(expected[i]) - int(actual[i])));
  if (maximum > 1)
    std::cerr << "Renderer parity failed: maximum channel difference "
              << maximum << "\n";
  assert(maximum <= 1);
}
static void ForceClientArrays() {
  ClearStudioGeometry();
  BeginStudioRenderFrame();
  StudioGeometry::g_Functions.Gen = nullptr;
  EndStudioRenderFrame();
}
static void TextureUploadStateTest() {
  ClearStudioTextures();
  GLuint sentinel=0;
  glGenTextures(1,&sentinel);glBindTexture(GL_TEXTURE_2D,sentinel);
  glPixelStorei(GL_UNPACK_ALIGNMENT,8);glPixelStorei(GL_UNPACK_ROW_LENGTH,7);
  glPixelStorei(GL_UNPACK_SKIP_ROWS,1);glPixelStorei(GL_UNPACK_SKIP_PIXELS,2);
  ExpectTightUpload=true;
  StudioMaterial valid;valid.Texture="tight-rgba";
  assert(StudioTexture(valid));
  StudioMaterial failing;failing.Texture="allocation-failure";
  FailTextureUpload=true;assert(!StudioTexture(failing));
  ExpectTightUpload=false;
  GLint binding=0,alignment=0,rowLength=0,skipRows=0,skipPixels=0;
  glGetIntegerv(GL_TEXTURE_BINDING_2D,&binding);glGetIntegerv(GL_UNPACK_ALIGNMENT,&alignment);
  glGetIntegerv(GL_UNPACK_ROW_LENGTH,&rowLength);glGetIntegerv(GL_UNPACK_SKIP_ROWS,&skipRows);
  glGetIntegerv(GL_UNPACK_SKIP_PIXELS,&skipPixels);
  assert(GLuint(binding)==sentinel && alignment==8 && rowLength==7 && skipRows==1 && skipPixels==2);
  glPixelStorei(GL_UNPACK_ALIGNMENT,4);glPixelStorei(GL_UNPACK_ROW_LENGTH,0);
  glPixelStorei(GL_UNPACK_SKIP_ROWS,0);glPixelStorei(GL_UNPACK_SKIP_PIXELS,0);
  glBindTexture(GL_TEXTURE_2D,0);glDeleteTextures(1,&sentinel);
  ClearStudioTextures();
}

static std::vector<float> DepthPixels() {
  std::vector<float> result(256*256);
  glReadPixels(0,0,256,256,GL_DEPTH_COMPONENT,GL_FLOAT,result.data());
  assert(glGetError()==GL_NO_ERROR);
  return result;
}

static void ParityTests() {
  TextureUploadStateTest();
  {
    StudioMaterial failing;failing.Texture="failed-upload";FailTextureUpload=true;
    assert(StudioTexture(failing)==0&&!glIsTexture(LastTexture)&&g_TextureCacheBytes==0);
    ClearStudioTextures();
    StudioMaterial valid;valid.Texture="valid-upload";GLuint id=StudioTexture(valid);assert(id&&glIsTexture(id));
    // Saturated accounting must recover without wrapping size_t during eviction.
    g_TextureCacheBytes=0;while(!g_TextureCache.empty())EvictOldestStudioTexture();
    assert(g_TextureCacheBytes==0&&!glIsTexture(id));
  }
  StudioMaterial mip;mip.Texture="mip-test";GLuint texture=StudioTexture(mip);assert(texture);glBindTexture(GL_TEXTURE_2D,texture);
  GLint filter=0,width=0;glGetTexParameteriv(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,&filter);glGetTexLevelParameteriv(GL_TEXTURE_2D,1,GL_TEXTURE_WIDTH,&width);
  assert(filter==GL_LINEAR_MIPMAP_LINEAR&&width==1);glBindTexture(GL_TEXTURE_2D,0);

  GameObject object("Parity");
  auto mesh = Model::FromObject(object);
  Model::Polygonize(mesh);
  Model::Triangulate(mesh);
  mesh.UV.assign(mesh.Positions.size() / 3 * 2, .5f);
  mesh.FaceMaterials.assign(mesh.Faces.size(), 0);
  for (size_t i = 0; i < mesh.FaceMaterials.size(); i += 2)
    mesh.FaceMaterials[i] = 1;
  StudioMaterial a, b;
  a.Color[0] = .5f;
  b.Color[1] = .2f;
  object.Materials = {a, b};
  for (int scenario = 0; scenario < 5; ++scenario) {
    if (scenario == 1)
      mesh.Normals.clear();
    if (scenario == 2)
      object.Materials[0].Texture = "synthetic-checker";
    if (scenario == 3) {
      mesh.Positions[0] += .2f;
      object.Color[1] = .3f;
    }
    if (scenario == 4) {
      mesh.UV.clear();
      glTexCoord2f(.5f, .5f); // state left by a different legacy mesh
    }
    Model::ToObject(object, mesh);
    ClearStudioGeometry();
    Draw(object, false);
    auto expected = Pixels();
    Draw(object, true);
    RequireParity(expected, Pixels());
    assert(g_StudioRenderStats.DrawCalls == 2);
    ForceClientArrays();
    Draw(object, true);
    RequireParity(expected, Pixels());
    assert(!g_StudioRenderStats.VBO && g_StudioRenderStats.DrawCalls == 2);
    ClearStudioGeometry();
  }
  // A shadow pass must use the same positions and depth without loading
  // any materials. It should submit all material groups in a single draw.
  ClearStudioTextures();
  a.Texture="depth-unneeded-a";b.Texture="depth-unneeded-b";
  object.Materials={a,b};
  Draw(object,true);
  auto litDepth=DepthPixels();
  assert(g_StudioRenderStats.DrawCalls==2 && !g_TextureCache.empty());
  assert(std::any_of(litDepth.begin(),litDepth.end(),[](float depth){return depth<.99f;}));
  ClearStudioTextures();
  for (bool cached : {true,false}) {
    Draw(object,cached,true);
    auto actual=DepthPixels();
    for(size_t i=0;i<actual.size();++i)assert(std::abs(actual[i]-litDepth[i])<1e-6f);
    assert(g_StudioRenderStats.DrawCalls==1 && g_TextureCache.empty());
  }
  ForceClientArrays();
  Draw(object,true,true);
  assert(!g_StudioRenderStats.VBO && g_StudioRenderStats.DrawCalls==1 && g_TextureCache.empty());
  ClearStudioGeometry();
  // Actual GL buffer destruction, context-independent CPU edits and cache
  // reuse.
  Draw(object, true);
  assert(g_StudioRenderStats.CacheMisses == 1);
  Draw(object, true);
  assert(g_StudioRenderStats.CacheHits == 1);
  object.Position[0] = 3;
  Draw(object, true);
  assert(g_StudioRenderStats.CacheHits == 1);
  object.Vertices[0] += .2f;
  Draw(object, true);
  assert(g_StudioRenderStats.CacheMisses == 1);
  ClearStudioGeometry();
  assert(StudioGeometry::g_Entries.empty());
  std::cerr << "PASS: OpenGL legacy/VBO/client-array pixel parity, textured "
               "flat/smooth materials and in-place edits\n";
}
static GameObject Grid() {
  StudioMesh mesh;
  const uint32_t side = 96;
  for (uint32_t y = 0; y < side; ++y)
    for (uint32_t x = 0; x < side; ++x) {
      mesh.Positions.insert(
          mesh.Positions.end(),
          {float(x) * 2 / (side - 1) - 1, float(y) * 2 / (side - 1) - 1, 0});
      mesh.UV.insert(mesh.UV.end(),
                     {float(x) / (side - 1), float(y) / (side - 1)});
    }
  for (uint32_t y = 0; y + 1 < side; ++y)
    for (uint32_t x = 0; x + 1 < side; ++x) {
      uint32_t i = y * side + x;
      mesh.Faces.push_back({i, i + 1, i + side + 1, i + side});
    }
  Model::Triangulate(mesh);
  GameObject object("Submission benchmark");
  Model::ToObject(object, mesh);
  object.Materials.push_back(StudioMaterial());
  return object;
}
static void Measure(const GameObject &object, const char *name, bool cached,
                    bool cold, bool depthOnly = false,
                    const char *scenario = "mesh_submission") {
  std::vector<double> samples;
  for (int run = 0; run < 5; ++run) {
    if (cold)
      ClearStudioGeometry();
    if (!cold)
      Draw(object, cached, depthOnly); // warm-up and driver cache excluded
    auto start = std::chrono::steady_clock::now();
    const int repeats = cold ? 1 : 8;
    for (int i = 0; i < repeats; ++i)
      Draw(object, cached, depthOnly);
    auto end = std::chrono::steady_clock::now();
    samples.push_back(
        std::chrono::duration<double, std::milli>(end - start).count() /
        repeats);
  }
  std::sort(samples.begin(), samples.end());
  std::cout << scenario << "," << name << "," << object.Indices.size() / 3
            << "," << g_StudioRenderStats.DrawCalls << "," << std::fixed
            << std::setprecision(6) << samples[2] << ","
            << g_StudioRenderStats.CacheBytes << ","
            << int(cached && g_StudioRenderStats.VBO) << "\n";
}
int main() {
  // This helper prints PASS to cout; keep all diagnostics away from CSV stdout.
  std::ostringstream diagnostics;
  auto *old = std::cout.rdbuf(diagnostics.rdbuf());
  CheckRenderCacheRegressions();
  std::cout.rdbuf(old);
  std::cerr << diagnostics.str();
  SDL_SetMainReady();
  if (SDL_Init(SDL_INIT_VIDEO) != 0) {
    std::cerr << SDL_GetError() << "\n";
    return 1;
  }
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
  SDL_Window *window = SDL_CreateWindow("Render parity", 0, 0, 256, 256,
                                        SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
  if (!window) {
    std::cerr << SDL_GetError() << "\n";
    return 1;
  }
  auto context = SDL_GL_CreateContext(window);
  if (!context) {
    std::cerr << SDL_GetError() << "\n";
    return 1;
  }
  SDL_GL_SetSwapInterval(0);
  const auto *renderer = glGetString(GL_RENDERER);
  std::cerr << "OpenGL renderer: "
            << (renderer ? reinterpret_cast<const char *>(renderer) : "unknown")
            << "\n";
  ParityTests();
  auto grid = Grid();
  std::cout << "scenario,implementation,triangles,draw_calls,median_ms,cache_"
               "bytes,vbo\n";
  ClearStudioGeometry();
  Measure(grid, "cpp_1.0.1_immediate", false, false);
  ClearStudioGeometry();
  Measure(grid, "cached_vbo_warm", true, false);
  Measure(grid, "cached_vbo_cold", true, true);
  ForceClientArrays();
  Measure(grid, "cached_client_arrays_warm", true, false);
  ClearStudioTextures();
  // Same grid and depth pixels: compare the old full-material submission
  // with the shadow-only path. Times are local to the current GL driver.
  grid.Materials.resize(12);
  for(size_t i=0;i<grid.Materials.size();++i)
    grid.Materials[i].Texture="render-bench-"+std::to_string(i);
  grid.FaceMaterials.resize(grid.Faces.size());
  for(size_t i=0;i<grid.FaceMaterials.size();++i)
    grid.FaceMaterials[i]=uint32_t(i%grid.Materials.size());
  glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE);
  Measure(grid,"full_material",true,false,false,"shadow_submission");
  Measure(grid,"depth_only",true,false,true,"shadow_submission");
  glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
  ClearStudioTextures();
  SDL_GL_DeleteContext(context);
  SDL_DestroyWindow(window);
  SDL_Quit();
}
