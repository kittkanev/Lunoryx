#pragma once
#include "src/io/asset_io.h"
#include <cstddef>
#include <memory>
#ifndef LUNORYX_RENDER_PARITY_TEST
#include "src/render/scene_shadows.h"
#endif
struct StudioRenderStats {
  size_t DrawCalls = 0, Triangles = 0, CacheHits = 0, CacheMisses = 0;
  size_t UploadedBytes = 0, CacheBytes = 0, CulledObjects = 0;
  bool VBO = false;
};
static StudioRenderStats g_StudioRenderStats;
static bool g_StudioMeshCaching = true;
static bool g_StudioTexturesEnabled=true;
static void ClearStudioGeometry();
struct CachedStudioTexture {
  GLuint Id = 0;
  std::string Error;
  size_t Bytes=0;uint64_t LastUse=0;
};
static std::map<std::string, CachedStudioTexture> g_TextureCache;
static uint32_t g_TextureGeneration = 1;
static size_t g_TextureCacheBytes=0;static uint64_t g_TextureClock=0;
static const size_t kTextureBudget=128*1024*1024;
static void EvictOldestStudioTexture() {
  auto oldest=std::min_element(g_TextureCache.begin(),g_TextureCache.end(),[](const std::pair<const std::string,CachedStudioTexture>& a,const std::pair<const std::string,CachedStudioTexture>& b){return a.second.LastUse<b.second.LastUse;});
  if(oldest==g_TextureCache.end())return;
  if(oldest->second.Id)glDeleteTextures(1,&oldest->second.Id);
  g_TextureCacheBytes-=std::min(g_TextureCacheBytes,oldest->second.Bytes);
  g_TextureCache.erase(oldest);++g_TextureGeneration;
}
static std::string StudioTextureKey(const StudioMaterial &m) {
  try {
  if (m.Image.empty()) {
    auto embedded=VirtualAssets().find(NormalizePath(m.Texture));
    if(embedded!=VirtualAssets().end()){uint64_t h=1469598103934665603ULL;for(auto byte:embedded->second)h=(h^byte)*1099511628211ULL;return m.Texture+":"+std::to_string(h);}
    std::unique_ptr<FILE,int(*)(FILE*)> file(AssetOpen(m.Texture,"rb"),std::fclose);
    if(!file)return m.Texture+":missing";
#ifdef _WIN32
    BY_HANDLE_FILE_INFORMATION info={};HANDLE handle=reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(file.get())));
    if(!GetFileInformationByHandle(handle,&info))return m.Texture+":unavailable";
    return m.Texture+":"+std::to_string(info.nFileIndexHigh)+":"+std::to_string(info.nFileIndexLow)+":"+std::to_string(info.ftLastWriteTime.dwHighDateTime)+":"+std::to_string(info.ftLastWriteTime.dwLowDateTime)+":"+std::to_string(info.nFileSizeLow);
#else
    struct stat info={};if(fstat(fileno(file.get()),&info))return m.Texture+":unavailable";
#ifdef __APPLE__
    const auto modified=info.st_mtimespec;
#else
    const auto modified=info.st_mtim;
#endif
    return m.Texture+":"+std::to_string(info.st_ino)+":"+std::to_string(info.st_size)+":"+std::to_string(modified.tv_sec)+":"+std::to_string(modified.tv_nsec);
#endif
  }
  uint64_t h = 1469598103934665603ULL;
  for (auto b : m.Image)
    h = (h ^ b) * 1099511628211ULL;
  return "embedded:" + std::to_string(h);
  }catch(const std::exception&){return m.Texture+":unavailable";}
}
static GLuint StudioTexture(const StudioMaterial &material) {
  if (!g_StudioTexturesEnabled || (material.Texture.empty() && material.Image.empty()))
    return 0;
  auto key = StudioTextureKey(material);
  auto found = g_TextureCache.find(key);
  if (found != g_TextureCache.end()) {
    found->second.LastUse=++g_TextureClock;
    material.CachedTexture = found->second.Id;
    material.TextureGeneration = g_TextureGeneration;
    return found->second.Id;
  }
  CachedStudioTexture value;
  struct UploadGuard {
    CachedStudioTexture &Value;
    ~UploadGuard(){if(Value.Id)glDeleteTextures(1,&Value.Id);}
  } guard{value};
  try {
    auto image = DecodeMaterialImage(material);
    value.Bytes=size_t(image.width)*image.height*4*4/3+16;
    std::vector<unsigned char> previous=std::move(image.image),next;
    // Both alternating mip buffers have their maximum capacity before any GL
    // allocation. Swapping and shrinking them never allocates during upload.
    next.reserve(size_t(std::max(1,image.width/2))*std::max(1,image.height/2)*4);
    while(!g_TextureCache.empty()&&(g_TextureCacheBytes+value.Bytes>kTextureBudget||g_TextureCache.size()>=256))EvictOldestStudioTexture();
    // Upload tightly packed RGBA regardless of state left by another pass.
    // Save after eviction so a deleted texture is never rebound on exit.
    struct TextureUploadState {
      GLint Binding = 0;
      TextureUploadState() {
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &Binding);
        glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
      }
      ~TextureUploadState() {
        glPopClientAttrib();
        glBindTexture(GL_TEXTURE_2D, GLuint(Binding));
      }
    } uploadState;
    glGenTextures(1, &value.Id);
    glBindTexture(GL_TEXTURE_2D, value.Id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, image.width, image.height, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, previous.data());
    // Build every mip level, including NPOT images, on OpenGL 2.1 drivers.
    int width=image.width,height=image.height,level=0;
    while(width>1||height>1){
      int w=std::max(1,width/2),h=std::max(1,height/2);next.resize(size_t(w)*h*4);
      for(int y=0;y<h;++y)for(int x=0;x<w;++x)for(int c=0;c<4;++c){
        unsigned sum=0,count=0;
        int x0=x*width/w,x1=(x+1)*width/w,y0=y*height/h,y1=(y+1)*height/h;
        for(int sy=y0;sy<y1;++sy)for(int sx=x0;sx<x1;++sx){sum+=previous[(size_t(sy)*width+sx)*4+c];++count;}
        next[(size_t(y)*w+x)*4+c]=static_cast<unsigned char>((sum+count/2)/count);
      }
      glTexImage2D(GL_TEXTURE_2D,++level,GL_RGBA,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,next.data());previous.swap(next);width=w;height=h;
    }
  } catch (const std::exception &e) {
    if(value.Id)glDeleteTextures(1,&value.Id);
    value.Id=0;value.Bytes=0;
    value.Error = e.what();
    AppendConsole(value.Error + "\n");
  }
  // Failed/missing images also occupy entries; bound those before caching.
  while(g_TextureCache.size()>=256)EvictOldestStudioTexture();
  value.LastUse=++g_TextureClock;
  g_TextureCache.emplace(key,value); // guard also owns the ID if insertion throws
  g_TextureCacheBytes+=value.Bytes;
  material.CachedTexture = value.Id;
  material.TextureGeneration = g_TextureGeneration;
  ++g_TextureGeneration;material.TextureGeneration=g_TextureGeneration;
  GLuint uploaded=value.Id;value.Id=0;
  return uploaded;
}
static void ClearStudioTextures() {
  ClearStudioGeometry();
  for (const auto &t : g_TextureCache)
    if (t.second.Id)
      glDeleteTextures(1, &t.second.Id);
  g_TextureCache.clear();g_TextureCacheBytes=0;
  ++g_TextureGeneration;
}
static void RenderLitMeshLegacy(const GameObject &object, bool depthOnly = false) {
  static StudioMesh primitives[5];
  const StudioMesh *primitive = nullptr;
  if (object.Vertices.empty()) {
    auto &mesh = primitives[int(object.Type)];
    if (mesh.Positions.empty()) {
      GameObject shape("Primitive", object.Type);
      mesh = Model::FromObject(shape);
      Model::Triangulate(mesh);
      if(object.Type==MeshType::Cube||object.Type==MeshType::Pyramid||object.Type==MeshType::Plane)mesh.Normals.clear();
    }
    primitive = &mesh;
  }
  const auto &positions = primitive ? primitive->Positions : object.Vertices;
  const auto &indices = primitive ? primitive->Indices : object.Indices;
  const auto &normals = primitive ? primitive->Normals : object.Normals;
  const auto &uv = primitive ? primitive->UV : object.UV;
  const auto &colors = primitive ? primitive->Colors : object.VertexColors;
  const auto &faces = primitive ? primitive->Faces : object.Faces;
  const auto &materials =
      primitive ? primitive->FaceMaterials : object.FaceMaterials;
  if (depthOnly) {
    if (indices.empty()) return;
    glBegin(GL_TRIANGLES);
    for (uint32_t index : indices)
      glVertex3fv(positions.data() + size_t(index) * 3);
    glEnd();
    ++g_StudioRenderStats.DrawCalls;
    g_StudioRenderStats.Triangles += indices.size() / 3;
    return;
  }
  glEnable(GL_LIGHTING);
  glEnable(GL_LIGHT0);
  glEnable(GL_NORMALIZE);
  glEnable(GL_COLOR_MATERIAL);
  glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);
  GLfloat light[] = {-.4f, .8f, 1, 0}, ambient[] = {.25f, .25f, .3f, 1},
          diffuse[] = {.85f, .85f, .85f, 1};
  glLightfv(GL_LIGHT0, GL_POSITION, light);
  glLightfv(GL_LIGHT0, GL_AMBIENT, ambient);
  glLightfv(GL_LIGHT0, GL_DIFFUSE, diffuse);
  StudioMaterial fallback;
  std::copy(object.Color, object.Color + 3, fallback.Color);
  fallback.Metallic = object.Metallic;
  fallback.Roughness = object.Roughness;
  size_t triangle = 0,
         faceCount = faces.empty() ? indices.size() / 3 : faces.size();
  for (size_t face = 0; face < faceCount; ++face) {
    uint32_t slot = materials.empty() ? 0 : materials[face];
    const auto &material =
        slot < object.Materials.size() ? object.Materials[slot] : fallback;
    GLuint texture = StudioTexture(material);
    if (texture) {
      glEnable(GL_TEXTURE_2D);
      glBindTexture(GL_TEXTURE_2D, texture);
    } else
      glDisable(GL_TEXTURE_2D);
    GLfloat specular[] = {.04f + material.Metallic * .7f,
                          .04f + material.Metallic * .7f,
                          .04f + material.Metallic * .7f, 1};
    glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, specular);
    glMaterialf(GL_FRONT_AND_BACK, GL_SHININESS,
                std::max(1.f, (1 - material.Roughness) * 100));
    g_SceneShadows.Material(texture != 0, material.Metallic,
                            material.Roughness);
    ++g_StudioRenderStats.DrawCalls;
    glBegin(GL_TRIANGLES);
    size_t triangles = faces.empty() ? 1 : faces[face].size() - 2;
    for (size_t t = 0; t < triangles; ++t, ++triangle) {
      ++g_StudioRenderStats.Triangles;
      Vec3 normal = {0, 1, 0};
      if (normals.size() != positions.size()) {
        auto a = indices[triangle * 3] * 3, b = indices[triangle * 3 + 1] * 3,
             c = indices[triangle * 3 + 2] * 3;
        normal = Model::Unit(Cross(
            {positions[b] - positions[a], positions[b + 1] - positions[a + 1],
             positions[b + 2] - positions[a + 2]},
            {positions[c] - positions[a], positions[c + 1] - positions[a + 1],
             positions[c + 2] - positions[a + 2]}));
      }
      for (int corner = 0; corner < 3; ++corner) {
        uint32_t v = indices[triangle * 3 + corner];
        float color[3];
        for (int k = 0; k < 3; ++k)
          color[k] = material.Color[k] *
                     (object.Materials.empty() ? 1 : object.Color[k]) *
                     (colors.empty() ? 1 : colors[v * 3 + k]);
        glColor3fv(color);
        if (normals.size() == positions.size())
          glNormal3fv(normals.data() + v * 3);
        else
          glNormal3f(normal.x, normal.y, normal.z);
        // A mesh without UVs must not inherit the previous mesh's last
        // immediate-mode texture coordinate. Match the cached path.
        if (uv.empty())
          glTexCoord2f(0, 0);
        else
          glTexCoord2f(uv[v * 2], uv[v * 2 + 1]);
        glVertex3fv(positions.data() + v * 3);
      }
    }
    glEnd();
  }
  glBindTexture(GL_TEXTURE_2D, 0);
  glDisable(GL_TEXTURE_2D);
  glDisable(GL_COLOR_MATERIAL);
  glDisable(GL_NORMALIZE);
  glDisable(GL_LIGHT0);
  glDisable(GL_LIGHTING);
}

#include "src/render/render_geometry.h"
static void RenderLitMesh(const GameObject &object, bool depthOnly = false) {
  if (!g_StudioMeshCaching) {
    RenderLitMeshLegacy(object, depthOnly);
    return;
  }
  static StudioMesh primitives[5];
  const StudioMesh *primitive = nullptr;
  if (object.Vertices.empty()) {
    int type = int(object.Type);
    if (type < 0 || type >= 5)
      return;
    auto &mesh = primitives[type];
    if (mesh.Positions.empty()) {
      GameObject shape("Primitive", object.Type);
      mesh = Model::FromObject(shape);
      Model::Triangulate(mesh);
      if(object.Type==MeshType::Cube||object.Type==MeshType::Pyramid||object.Type==MeshType::Plane)mesh.Normals.clear();
    }
    primitive = &mesh;
  }
  const StudioGeometry::MeshView view = {
      primitive ? primitive->Positions : object.Vertices,
      primitive ? primitive->Normals : object.Normals,
      primitive ? primitive->Colors : object.VertexColors,
      primitive ? primitive->UV : object.UV,
      primitive ? primitive->Indices : object.Indices,
      primitive ? primitive->FaceMaterials : object.FaceMaterials,
      primitive ? primitive->Faces : object.Faces};
  StudioGeometry::Entry *entry = nullptr;
  try {
    entry = StudioGeometry::Get(object, view);
  } catch (const std::exception &error) {
    AppendConsole(std::string("Mesh cache: ") + error.what() + "\n");
  }
  if (!entry) {
    RenderLitMeshLegacy(object, depthOnly);
    return;
  }
  if (!StudioGeometry::Visible(*entry, object)) {
    ++g_StudioRenderStats.CulledObjects;
    return;
  }
  auto &functions = StudioGeometry::g_Functions;
  const bool vbo = entry->VertexBuffer != 0;
  if (functions.Bind) {
    functions.Bind(GL_ARRAY_BUFFER, vbo ? entry->VertexBuffer : 0);
    functions.Bind(GL_ELEMENT_ARRAY_BUFFER, vbo ? entry->IndexBuffer : 0);
  }
  const unsigned char *pointer =
      vbo ? nullptr
          : reinterpret_cast<const unsigned char *>(entry->Vertices.data());
  const auto offset = [&](size_t bytes) -> const void * {
    return vbo ? reinterpret_cast<const void *>(bytes) : pointer + bytes;
  };
  if (depthOnly) {
    // All material batches are contiguous in the index buffer. Opaque depth
    // needs positions only; touching textures here caused unnecessary work.
    if (!entry->Batches.empty()) {
      const auto &last = entry->Batches.back();
      const size_t count = last.Offset + last.Count;
      glEnableClientState(GL_VERTEX_ARRAY);
      glVertexPointer(3, GL_FLOAT, sizeof(StudioGeometry::Vertex),
                      offset(offsetof(StudioGeometry::Vertex, Position)));
      glDrawElements(GL_TRIANGLES, GLsizei(count), GL_UNSIGNED_INT,
                     vbo ? nullptr : entry->Elements.data());
      glDisableClientState(GL_VERTEX_ARRAY);
      ++g_StudioRenderStats.DrawCalls;
      g_StudioRenderStats.Triangles += count / 3;
    }
    if (functions.Bind) {
      functions.Bind(GL_ARRAY_BUFFER, 0);
      functions.Bind(GL_ELEMENT_ARRAY_BUFFER, 0);
    }
    return;
  }

  glEnable(GL_LIGHTING);
  glEnable(GL_LIGHT0);
  glEnable(GL_NORMALIZE);
  glEnable(GL_COLOR_MATERIAL);
  glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);
  GLfloat light[] = {-.4f, .8f, 1, 0}, ambient[] = {.25f, .25f, .3f, 1},
          diffuse[] = {.85f, .85f, .85f, 1};
  glLightfv(GL_LIGHT0, GL_POSITION, light);
  glLightfv(GL_LIGHT0, GL_AMBIENT, ambient);
  glLightfv(GL_LIGHT0, GL_DIFFUSE, diffuse);
  if (functions.ClientTexture)
    functions.ClientTexture(GL_TEXTURE0);
  glEnableClientState(GL_VERTEX_ARRAY);
  glEnableClientState(GL_NORMAL_ARRAY);
  glEnableClientState(GL_COLOR_ARRAY);
  glEnableClientState(GL_TEXTURE_COORD_ARRAY);
  glVertexPointer(3, GL_FLOAT, sizeof(StudioGeometry::Vertex),
                  offset(offsetof(StudioGeometry::Vertex, Position)));
  glNormalPointer(GL_FLOAT, sizeof(StudioGeometry::Vertex),
                  offset(offsetof(StudioGeometry::Vertex, Normal)));
  glColorPointer(3, GL_FLOAT, sizeof(StudioGeometry::Vertex),
                 offset(offsetof(StudioGeometry::Vertex, Color)));
  glTexCoordPointer(2, GL_FLOAT, sizeof(StudioGeometry::Vertex),
                    offset(offsetof(StudioGeometry::Vertex, UV)));
  StudioMaterial fallback;
  fallback.Metallic = object.Metallic;
  fallback.Roughness = object.Roughness;
  for (const auto &batch : entry->Batches) {
    const auto &material = batch.Material < object.Materials.size()
                               ? object.Materials[batch.Material]
                               : fallback;
    GLuint texture = StudioTexture(material);
    if (texture) {
      glEnable(GL_TEXTURE_2D);
      glBindTexture(GL_TEXTURE_2D, texture);
    } else
      glDisable(GL_TEXTURE_2D);
    GLfloat specular[] = {.04f + material.Metallic * .7f,
                          .04f + material.Metallic * .7f,
                          .04f + material.Metallic * .7f, 1};
    glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, specular);
    glMaterialf(GL_FRONT_AND_BACK, GL_SHININESS,
                std::max(1.f, (1 - material.Roughness) * 100));
    g_SceneShadows.Material(texture != 0, material.Metallic,
                            material.Roughness);
    const void *elements =
        vbo ? reinterpret_cast<const void *>(batch.Offset * sizeof(uint32_t))
            : entry->Elements.data() + batch.Offset;
    glDrawElements(GL_TRIANGLES, GLsizei(batch.Count), GL_UNSIGNED_INT,
                   elements);
    ++g_StudioRenderStats.DrawCalls;
    g_StudioRenderStats.Triangles += batch.Count / 3;
  }
  glDisableClientState(GL_VERTEX_ARRAY);
  glDisableClientState(GL_NORMAL_ARRAY);
  glDisableClientState(GL_COLOR_ARRAY);
  glDisableClientState(GL_TEXTURE_COORD_ARRAY);
  if (functions.Bind) {
    functions.Bind(GL_ARRAY_BUFFER, 0);
    functions.Bind(GL_ELEMENT_ARRAY_BUFFER, 0);
  }
  glBindTexture(GL_TEXTURE_2D, 0);
  glDisable(GL_TEXTURE_2D);
  glDisable(GL_COLOR_MATERIAL);
  glDisable(GL_NORMALIZE);
  glDisable(GL_LIGHT0);
  glDisable(GL_LIGHTING);
}
