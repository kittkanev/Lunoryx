#include <SDL.h>
#include <SDL_opengl.h>
extern "C" {
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}
#include <iostream>
#include <vector>
#include <string>
#include <cstring>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <algorithm>
#include "src/core/test_environment.h"

#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_opengl3.h"

#define TINYGLTF_IMPLEMENTATION
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
// tinygltf requires json
#include <tiny_gltf.h>

#include "src/core/scene_tools.h"
#include "src/core/mesh_modeling.h"
#include "src/core/mesh_uv.h"
#include "src/core/geometry_nodes.h"
#include "src/io/file_output.h"
#include "src/io/asset_io.h"
#include "src/scripting/worker_process.h"
#include "engine_version.h"
#include "src/editor/editor_transform.h"
#include "src/editor/editor_camera_math.h"
#include "src/editor/viewport_selection.h"
#include "extensions/ImGuizmo/ImGuizmo.h"
#include <limits>
#include <exception>
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif
static const size_t MAX_CONSOLE_LINES = 500;

// Global state
std::vector<GameObject> g_Objects;
int g_SelectedObjectIndex = -1;
lua_State* g_LuaState = nullptr;
static bool g_LuaClosing=false;
static bool g_McpActive=false,g_McpCanWrite=false,g_McpCanRun=false;
static int l_require_module(lua_State*);
static void InstallLuaryxApi(lua_State*);
static int l_object_id(lua_State* L){lua_Integer i=luaL_checkinteger(L,1);if(i<0||size_t(i)>=g_Objects.size())return 0;lua_pushinteger(L,lua_Integer(g_Objects[size_t(i)].Id));return 1;}
static int l_object_index(lua_State* L){lua_Integer id=luaL_checkinteger(L,1);int result=-1;for(size_t i=0;i<g_Objects.size();++i)if(id>0&&g_Objects[i].Id==uint64_t(id)){result=int(i);break;}lua_pushinteger(L,result);return 1;}
static int l_find_objects(lua_State* L){const char* name=luaL_checkstring(L,1);lua_newtable(L);int n=0;for(const auto& object:g_Objects)if(object.Name==name){lua_pushinteger(L,lua_Integer(object.Id));lua_rawseti(L,-2,++n);}return 1;}
bool g_SimulationRunning = true;
bool g_ShowGrid = true;
bool g_ShowAxes = true;
bool g_GlobalWireframe = false;
bool g_AutoScrollConsole = true;
bool g_ConsoleScrollToBottom = false;
char g_OutlinerFilter[128] = "";

std::vector<std::string> g_ConsoleLines;
std::string g_ConsoleOutput = "";

bool g_PhysicsRunning=false;
static bool g_AnimationPreview=false,g_PreviewPlaying=false;
static bool g_ShowDebug=false,g_DebugPaused=false,g_DebugStep=false,g_DebugBounds=false;
static std::string g_LastLuaError;
PhysicsState g_Physics;
std::vector<GameObject> g_PlaySnapshot;
int g_SkyPreset=0;
float g_SkyTop[3]={.12f,.31f,.58f},g_SkyBottom[3]={.64f,.8f,.94f};
static void ApplySkyPreset(int preset) {
    static const float top[][3]={{.12f,.31f,.58f},{.19f,.08f,.3f},{.005f,.012f,.04f}};
    static const float bottom[][3]={{.64f,.8f,.94f},{1,.38f,.16f},{.06f,.11f,.22f}};
    if(preset<0||preset>2)return;
    g_SkyPreset=preset;std::copy(top[preset],top[preset]+3,g_SkyTop);std::copy(bottom[preset],bottom[preset]+3,g_SkyBottom);
}
static void AppendConsole(const std::string& msg);
#include "src/runtime/studio_sounds.h"
#include "src/runtime/game_state.h"
#include "src/core/scene_animation.h"
#include "src/runtime/gameplay_runtime.h"
#include "src/editor/script_document.h"
#include "src/editor/editor_history.h"
static float g_PlayTop[3],g_PlayBottom[3];
static int g_PlaySky=0;
static PhysicsState g_PlayPhysics;

static void StartSimulation();
static void StopSimulation();
static void CreateSampleGame();

char g_ScriptBuffer[1024 * 16] =
    "-- Lunoryx: Interactive Demo Script\n"
    "print('Initializing procedural scene...', true, nil)\n"
    "clear_scene()\n\n"
    "local sun = add_object('Sun', 'sphere')\n"
    "set_position(sun, 0, 1.5, 0)\n"
    "set_scale(sun, 1.4, 1.4, 1.4)\n"
    "set_color(sun, 1.0, 0.8, 0.2)\n\n"
    "local planet = add_object('Orbiting Planet', 'cube')\n"
    "set_scale(planet, 0.7, 0.7, 0.7)\n"
    "set_color(planet, 0.2, 0.6, 1.0)\n\n"
    "local moon = add_object('Moon Pyramid', 'pyramid')\n"
    "set_scale(moon, 0.4, 0.4, 0.4)\n"
    "set_color(moon, 0.9, 0.3, 0.5)\n\n"
    "local angle = 0\n"
    "function on_update(dt)\n"
    "    angle = angle + dt * 1.5\n"
    "    local px = math.cos(angle) * 4.0\n"
    "    local pz = math.sin(angle) * 4.0\n"
    "    set_position(planet, px, 1.5, pz)\n"
    "    set_rotation(planet, angle * 30, angle * 60, 0)\n\n"
    "    local mx = px + math.cos(angle * 3.0) * 1.3\n"
    "    local mz = pz + math.sin(angle * 3.0) * 1.3\n"
    "    set_position(moon, mx, 1.5 + math.sin(angle * 2.0) * 0.4, mz)\n"
    "    set_rotation(moon, 0, -angle * 120, 0)\n"
    "end\n";

// Forward declarations
static bool ExportGLB(const std::string& filename);
static void InitLuaState();
static void ShutdownLuaState();

// Bounded console output (fixes Bug #7: prevents unbounded growth & splits lines for ImGuiListClipper)
static void AppendConsole(const std::string& msg) {
    size_t start = 0;
    while (start < msg.size()) {
        size_t pos = msg.find('\n', start);
        std::string line = (pos == std::string::npos)
            ? msg.substr(start,4096)
            : msg.substr(start, std::min(size_t(4096),pos-start));
        if (!line.empty() || pos != std::string::npos) {
            g_ConsoleLines.push_back(line);
            if (g_ConsoleLines.size() > MAX_CONSOLE_LINES) {
                g_ConsoleLines.erase(g_ConsoleLines.begin(),
                                     g_ConsoleLines.begin() + (g_ConsoleLines.size() - MAX_CONSOLE_LINES));
            }
        }
        if (pos == std::string::npos) break;
        start = pos + 1;
    }

    g_ConsoleOutput.append(msg,0,std::min(msg.size(),size_t(64*1024)));
    if (g_ConsoleOutput.size() > 64 * 1024) {
        g_ConsoleOutput.erase(0, g_ConsoleOutput.size() - 48 * 1024);
    }
    g_ConsoleScrollToBottom = true;
}

#include "src/editor/editor_preferences.h"
static StudioHistory g_ObjectHistory;

static void ClearConsole() {
    g_ConsoleLines.clear();
    g_ConsoleOutput.clear();
}

// The conversion may call a user-defined __tostring and must run protected.
static int LuaToString(lua_State* L) {
    luaL_tolstring(L, 1, nullptr);
    return 1;
}

static int l_print(lua_State* L) {
    const int count = lua_gettop(L);
    bool conversionFailed = false;
    {
        std::string line;
        for (int i = 1; i <= count; ++i) {
            lua_pushcfunction(L, LuaToString);
            lua_pushvalue(L, i);
            if (lua_pcall(L, 1, 1, 0) != LUA_OK) {
                conversionFailed = true;
                break;
            }
            size_t length = 0;
            const char* value = lua_tolstring(L, -1, &length);
            line.append(value, std::min(length, size_t(4096)-std::min(line.size(),size_t(4096))));
            lua_pop(L, 1);
            if (i < count && line.size()<4096) line += "\t";
        }
        if (!conversionFailed) AppendConsole(line + "\n");
    }
    // Destroy C++ objects before Lua propagates the error via longjmp.
    if (conversionFailed) return lua_error(L);
    return 0;
}

// Used only at the C++ host boundary, where Lua errors are handled by pcall.
class LuaStackGuard {
public:
    explicit LuaStackGuard(lua_State* state) : state_(state), top_(lua_gettop(state)) {}
    ~LuaStackGuard() { lua_settop(state_, top_); }
    LuaStackGuard(const LuaStackGuard&) = delete;
    LuaStackGuard& operator=(const LuaStackGuard&) = delete;
private:
    lua_State* state_;
    int top_;
};

#include "src/scripting/lua_sandbox.h"
class LuaExecutionGuard {
public:
    explicit LuaExecutionGuard(lua_State* L)
        : state_(L), previous_(lua_gethook(L)), mask_(lua_gethookmask(L)), count_(lua_gethookcount(L)) {
        g_LuaBudget.Remaining=1000000;g_LuaBudget.Exhausted=false;
        lua_sethook(L, LuaInstructionLimit, LUA_MASKCOUNT, 1000);
    }
    ~LuaExecutionGuard() { lua_sethook(state_, previous_, mask_, count_); }
    LuaExecutionGuard(const LuaExecutionGuard&) = delete;
    LuaExecutionGuard& operator=(const LuaExecutionGuard&) = delete;
private:
    lua_State* state_;
    lua_Hook previous_;
    int mask_;
    int count_;
};

// C++ exceptions must not unwind through the Lua C runtime.
template<int (*Function)(lua_State*)>
static int LuaBinding(lua_State* L) {
    if(g_LuaClosing)return luaL_error(L,"Engine API unavailable during Lua finalization");
    char message[512] = {};
    try {
        return Function(L);
    } catch (const std::exception& error) {
        std::snprintf(message, sizeof(message), "Native API error: %s", error.what());
    } catch (...) {
        std::snprintf(message, sizeof(message), "Native API error: unknown exception");
    }
    // The exception object has been destroyed before Lua may longjmp.
    lua_pushstring(L, message);
    return lua_error(L);
}

static void ClearUpdateCallback(lua_State* L) {
    lua_pushglobaltable(L);
    for(const char* name:{"on_update","on_trigger","on_gui_click"}){lua_pushstring(L,name);lua_pushnil(L);lua_rawset(L,-3);}
    lua_pop(L,1);
}

static void PushUpdateCallback(lua_State* L) {
    lua_pushglobaltable(L);
    lua_pushliteral(L, "on_update");
    lua_rawget(L, -2);
    lua_remove(L, -2);
}

static float CheckFiniteNumber(lua_State* L, int argument) {
    const lua_Number value = luaL_checknumber(L, argument);
    if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
        luaL_argerror(L, argument, "expected a finite float");
    return static_cast<float>(value);
}

// Never invoke an error object's __tostring metamethod outside a protected call.
static std::string LuaErrorText(lua_State* L) {
    const char* message = lua_tostring(L, -1);
    return message ? message : luaL_typename(L, -1);
}

static const char* CheckObjectName(lua_State* L,int argument) {
    size_t length=0;const char* name=luaL_checklstring(L,argument,&length);
    if(length>255||std::memchr(name,'\0',length))luaL_argerror(L,argument,"name must be at most 255 bytes, without embedded NUL");
    return name;
}

// Lua: add_object(name, [type]) -> index (0-based)
static int l_add_object(lua_State *L) {
    const char* name = CheckObjectName(L, 1);
    MeshType type = MeshType::Cube;
    if (lua_gettop(L) >= 2 && lua_isstring(L, 2)) {
        type = ParseMeshType(lua_tostring(L, 2));
    }
    CheckObjectLimit(g_Objects.size());
    g_Objects.emplace_back(name, type);
    int idx = (int)g_Objects.size() - 1;
    AppendConsole("Added " + std::string(GetMeshTypeName(type)) + " '" + name + "' (index " + std::to_string(idx) + ")\n");
    lua_pushinteger(L, idx);
    return 1;
}

// Lua: remove_object(index) -> bool
static int l_remove_object(lua_State *L) {
    lua_Integer index = luaL_checkinteger(L, 1);
    if (index >= 0 && index < (int)g_Objects.size()) {
        g_Objects.erase(g_Objects.begin() + index);
        if (g_SelectedObjectIndex == index) {
            g_SelectedObjectIndex = -1;
        } else if (g_SelectedObjectIndex > index) {
            g_SelectedObjectIndex--;
        }
        lua_pushboolean(L, 1);
        return 1;
    }
    AppendConsole("Error: Object index " + std::to_string(index) + " out of bounds in remove_object\n");
    lua_pushboolean(L, 0);
    return 1;
}

// Lua: clear_scene()
static int l_clear_scene(lua_State *L) {
    (void)L;
    g_Objects.clear();
    g_SelectedObjectIndex = -1;
    return 0;
}

// Lua: find_object(name) -> index or -1
static int l_find_object(lua_State *L) {
    const char* name = CheckObjectName(L, 1);
    for (size_t i = 0; i < g_Objects.size(); ++i) {
        if (g_Objects[i].Name == name) {
            lua_pushinteger(L, (lua_Integer)i);
            return 1;
        }
    }
    lua_pushinteger(L, -1);
    return 1;
}

// Lua: set_position(index, x, y, z) - 0-based index (Fixes Bug #6: reports out-of-bounds index)
static int l_set_position(lua_State *L) {
    lua_Integer index = luaL_checkinteger(L, 1);
    float x = CheckFiniteNumber(L, 2);
    float y = CheckFiniteNumber(L, 3);
    float z = CheckFiniteNumber(L, 4);
    if (index >= 0 && index < (int)g_Objects.size()) {
        float values[3]={x,y,z};
        ValidateTransform(values,g_Objects[index].Rotation,g_Objects[index].Scale);
        g_Objects[index].Position[0] = x;
        g_Objects[index].Position[1] = y;
        g_Objects[index].Position[2] = z;
        lua_pushboolean(L, 1);
    } else {
        AppendConsole("Error: Object index " + std::to_string(index) +
                      " out of bounds in set_position (object count: " +
                      std::to_string(g_Objects.size()) + ")\n");
        lua_pushboolean(L, 0);
    }
    return 1;
}

// Lua: get_position(index) -> x, y, z
static int l_get_position(lua_State *L) {
    lua_Integer index = luaL_checkinteger(L, 1);
    if (index >= 0 && index < (int)g_Objects.size()) {
        lua_pushnumber(L, g_Objects[index].Position[0]);
        lua_pushnumber(L, g_Objects[index].Position[1]);
        lua_pushnumber(L, g_Objects[index].Position[2]);
        return 3;
    }
    AppendConsole("Error: Object index " + std::to_string(index) + " out of bounds in get_position\n");
    return 0;
}

// Lua: set_rotation(index, rx_deg, ry_deg, rz_deg)
static int l_set_rotation(lua_State *L) {
    lua_Integer index = luaL_checkinteger(L, 1);
    float rx = CheckFiniteNumber(L, 2);
    float ry = CheckFiniteNumber(L, 3);
    float rz = CheckFiniteNumber(L, 4);
    if (index >= 0 && index < (int)g_Objects.size()) {
        float values[3]={rx,ry,rz};
        ValidateTransform(g_Objects[index].Position,values,g_Objects[index].Scale);
        g_Objects[index].Rotation[0] = rx;
        g_Objects[index].Rotation[1] = ry;
        g_Objects[index].Rotation[2] = rz;
        lua_pushboolean(L, 1);
    } else {
        AppendConsole("Error: Object index " + std::to_string(index) + " out of bounds in set_rotation\n");
        lua_pushboolean(L, 0);
    }
    return 1;
}

// Lua: get_rotation(index) -> rx, ry, rz
static int l_get_rotation(lua_State *L) {
    lua_Integer index = luaL_checkinteger(L, 1);
    if (index >= 0 && index < (int)g_Objects.size()) {
        lua_pushnumber(L, g_Objects[index].Rotation[0]);
        lua_pushnumber(L, g_Objects[index].Rotation[1]);
        lua_pushnumber(L, g_Objects[index].Rotation[2]);
        return 3;
    }
    AppendConsole("Error: Object index " + std::to_string(index) + " out of bounds in get_rotation\n");
    return 0;
}

// Lua: set_scale(index, sx, sy, sz)
static int l_set_scale(lua_State *L) {
    lua_Integer index = luaL_checkinteger(L, 1);
    float sx = CheckFiniteNumber(L, 2);
    float sy = CheckFiniteNumber(L, 3);
    float sz = CheckFiniteNumber(L, 4);
    if (index >= 0 && index < (int)g_Objects.size()) {
        float values[3]={sx,sy,sz};
        ValidateTransform(g_Objects[index].Position,g_Objects[index].Rotation,values);
        g_Objects[index].Scale[0] = sx;
        g_Objects[index].Scale[1] = sy;
        g_Objects[index].Scale[2] = sz;
        lua_pushboolean(L, 1);
    } else {
        AppendConsole("Error: Object index " + std::to_string(index) + " out of bounds in set_scale\n");
        lua_pushboolean(L, 0);
    }
    return 1;
}

// Lua: get_scale(index) -> sx, sy, sz
static int l_get_scale(lua_State *L) {
    lua_Integer index = luaL_checkinteger(L, 1);
    if (index >= 0 && index < (int)g_Objects.size()) {
        lua_pushnumber(L, g_Objects[index].Scale[0]);
        lua_pushnumber(L, g_Objects[index].Scale[1]);
        lua_pushnumber(L, g_Objects[index].Scale[2]);
        return 3;
    }
    AppendConsole("Error: Object index " + std::to_string(index) + " out of bounds in get_scale\n");
    return 0;
}

// Lua: set_color(index, r, g, b)
static int l_set_color(lua_State *L) {
    lua_Integer index = luaL_checkinteger(L, 1);
    float r = CheckFiniteNumber(L, 2);
    float g = CheckFiniteNumber(L, 3);
    float b = CheckFiniteNumber(L, 4);
    if (index >= 0 && index < (int)g_Objects.size()) {
        g_Objects[index].Color[0] = std::max(0.0f, std::min(1.0f, r));
        g_Objects[index].Color[1] = std::max(0.0f, std::min(1.0f, g));
        g_Objects[index].Color[2] = std::max(0.0f, std::min(1.0f, b));
        lua_pushboolean(L, 1);
    } else {
        AppendConsole("Error: Object index " + std::to_string(index) + " out of bounds in set_color\n");
        lua_pushboolean(L, 0);
    }
    return 1;
}

// Lua: get_color(index) -> r, g, b
static int l_get_color(lua_State *L) {
    lua_Integer index = luaL_checkinteger(L, 1);
    if (index >= 0 && index < (int)g_Objects.size()) {
        lua_pushnumber(L, g_Objects[index].Color[0]);
        lua_pushnumber(L, g_Objects[index].Color[1]);
        lua_pushnumber(L, g_Objects[index].Color[2]);
        return 3;
    }
    AppendConsole("Error: Object index " + std::to_string(index) + " out of bounds in get_color\n");
    return 0;
}

// Lua: set_visible(index, visible)
static int l_set_visible(lua_State *L) {
    lua_Integer index = luaL_checkinteger(L, 1);
    if (index >= 0 && index < (int)g_Objects.size()) {
        g_Objects[index].Visible = lua_toboolean(L, 2) != 0;
        lua_pushboolean(L, 1);
    } else {
        AppendConsole("Error: Object index " + std::to_string(index) + " out of bounds in set_visible\n");
        lua_pushboolean(L, 0);
    }
    return 1;
}

// Lua: set_wireframe(index, wireframe)
static int l_set_wireframe(lua_State *L) {
    lua_Integer index = luaL_checkinteger(L, 1);
    if (index >= 0 && index < (int)g_Objects.size()) {
        g_Objects[index].Wireframe = lua_toboolean(L, 2) != 0;
        lua_pushboolean(L, 1);
    } else {
        AppendConsole("Error: Object index " + std::to_string(index) + " out of bounds in set_wireframe\n");
        lua_pushboolean(L, 0);
    }
    return 1;
}

// Lua: get_object_count() -> int
static int l_get_object_count(lua_State *L) {
    lua_pushinteger(L, (lua_Integer)g_Objects.size());
    return 1;
}

// Lua: get_time() -> seconds since SDL init
static int l_get_time(lua_State *L) {
    lua_pushnumber(L, (double)SDL_GetTicks() / 1000.0);
    return 1;
}

// Lua: export_glb(filename)
static int l_export_glb(lua_State *L) {
    if(g_McpActive&&!g_McpCanWrite){lua_pushboolean(L,0);return 1;}
    size_t filenameLength=0;
    const char* filename = luaL_checklstring(L, 1, &filenameLength);
    bool res=false;try{res=ExportGLB(ScriptAssetPath(std::string(filename,filenameLength)));}catch(const std::exception& e){AppendConsole(std::string("GLB export failed: ")+e.what()+"\n");}
    if (res) {
        AppendConsole(std::string("Successfully exported binary GLB to ") + filename + "\n");
    } else {
        AppendConsole(std::string("Failed to export GLB to ") + filename + "\n");
    }
    lua_pushboolean(L, res ? 1 : 0);
    return 1;
}

// Lua: duplicate_object(index [, name]) -> new index, or -1.
static int l_duplicate_object(lua_State* L) {
    lua_Integer index = luaL_checkinteger(L, 1);
    const char* name = luaL_optstring(L, 2, nullptr);
    if (index < 0 || index >= static_cast<lua_Integer>(g_Objects.size())) {
        lua_pushinteger(L, -1);
        return 1;
    }
    lua_pushinteger(L, DuplicateObject(g_Objects, static_cast<int>(index),
        name ? std::string(name) : g_Objects[index].Name + " Copy"));
    return 1;
}

static int l_set_name(lua_State* L) {
    lua_Integer index = luaL_checkinteger(L, 1);
    const char* name = CheckObjectName(L, 2);
    bool valid = index >= 0 && index < static_cast<lua_Integer>(g_Objects.size());
    if (valid) g_Objects[index].Name = name;
    lua_pushboolean(L, valid);
    return 1;
}

static int l_set_material(lua_State* L) {
    lua_Integer index = luaL_checkinteger(L, 1);
    float metallic = CheckFiniteNumber(L, 2);
    float roughness = CheckFiniteNumber(L, 3);
    bool valid = index >= 0 && index < static_cast<lua_Integer>(g_Objects.size());
    if (valid) {
        g_Objects[index].Metallic = std::max(0.0f, std::min(1.0f, metallic));
        g_Objects[index].Roughness = std::max(0.0f, std::min(1.0f, roughness));
    }
    lua_pushboolean(L, valid);
    return 1;
}

static int l_get_material(lua_State* L) {
    lua_Integer index = luaL_checkinteger(L, 1);
    if (index < 0 || index >= static_cast<lua_Integer>(g_Objects.size())) return 0;
    lua_pushnumber(L, g_Objects[index].Metallic);
    lua_pushnumber(L, g_Objects[index].Roughness);
    return 2;
}

#include "src/scripting/scene_bindings.h"
#include "src/scripting/model_commands.h"
#include "src/scripting/game_bindings.h"
#include "src/scripting/animation_bindings.h"

static void InitLuaState() {
    ShutdownLuaState();
    g_LuaBudget=LuaBudget();
    g_LuaState = lua_newstate(BoundedLuaAlloc, &g_LuaBudget);
    if (!g_LuaState) throw std::bad_alloc();
    OpenSandboxLibraries(g_LuaState);
    lua_register(g_LuaState, "make_editable", LuaBinding<l_make_editable>);
    lua_register(g_LuaState, "sculpt", LuaBinding<l_sculpt>);
    lua_register(g_LuaState, "merge_objects", LuaBinding<l_merge_objects>);
    lua_register(g_LuaState, "set_physics", LuaBinding<l_set_physics>);
    lua_register(g_LuaState, "set_velocity", LuaBinding<l_set_velocity>);
    lua_register(g_LuaState, "get_velocity", LuaBinding<l_get_velocity>);
    lua_register(g_LuaState, "set_character", LuaBinding<l_set_character>);
    lua_register(g_LuaState, "add_character", LuaBinding<l_add_character>);
    lua_register(g_LuaState, "set_property", LuaBinding<l_set_property>);
    lua_register(g_LuaState, "get_property", LuaBinding<l_get_property>);
    lua_register(g_LuaState, "set_skybox", LuaBinding<l_set_skybox>);
    lua_register(g_LuaState, "duplicate_object", LuaBinding<l_duplicate_object>);
    lua_register(g_LuaState, "set_name", LuaBinding<l_set_name>);
    lua_register(g_LuaState, "set_material", LuaBinding<l_set_material>);
    lua_register(g_LuaState, "get_material", LuaBinding<l_get_material>);

    lua_register(g_LuaState, "print",            LuaBinding<l_print>);
    lua_register(g_LuaState, "add_object",       LuaBinding<l_add_object>);
    lua_register(g_LuaState, "remove_object",    LuaBinding<l_remove_object>);
    lua_register(g_LuaState, "clear_scene",      LuaBinding<l_clear_scene>);
    lua_register(g_LuaState, "find_object",      LuaBinding<l_find_object>);
    lua_register(g_LuaState, "set_position",     LuaBinding<l_set_position>);
    lua_register(g_LuaState, "get_position",     LuaBinding<l_get_position>);
    lua_register(g_LuaState, "set_rotation",     LuaBinding<l_set_rotation>);
    lua_register(g_LuaState, "get_rotation",     LuaBinding<l_get_rotation>);
    lua_register(g_LuaState, "set_scale",        LuaBinding<l_set_scale>);
    lua_register(g_LuaState, "get_scale",        LuaBinding<l_get_scale>);
    lua_register(g_LuaState, "set_color",        LuaBinding<l_set_color>);
    lua_register(g_LuaState, "get_color",        LuaBinding<l_get_color>);
    lua_register(g_LuaState, "set_visible",      LuaBinding<l_set_visible>);
    lua_register(g_LuaState, "set_wireframe",    LuaBinding<l_set_wireframe>);
    lua_register(g_LuaState, "get_object_count", LuaBinding<l_get_object_count>);
    lua_register(g_LuaState, "get_time",         LuaBinding<l_get_time>);
    lua_register(g_LuaState, "export_glb",       LuaBinding<l_export_glb>);
    RegisterSoundBindings(g_LuaState);
    lua_register(g_LuaState,"object_id",LuaBinding<l_object_id>);lua_register(g_LuaState,"object_index",LuaBinding<l_object_index>);lua_register(g_LuaState,"find_objects",LuaBinding<l_find_objects>);lua_register(g_LuaState,"require",LuaBinding<l_require_module>);
    lua_newtable(g_LuaState);lua_setfield(g_LuaState,LUA_REGISTRYINDEX,"luaryx.modules");
    lua_newtable(g_LuaState);lua_setfield(g_LuaState,LUA_REGISTRYINDEX,"luaryx.loading");
    lua_register(g_LuaState,"animation_key",LuaBinding<l_animation_key>);
    lua_register(g_LuaState,"animation_config",LuaBinding<l_animation_config>);
    lua_register(g_LuaState,"animation_play",LuaBinding<l_animation_play>);
    lua_register(g_LuaState,"animation_stop",LuaBinding<l_animation_stop>);
    lua_register(g_LuaState,"set_trigger",LuaBinding<l_set_trigger>);
    lua_register(g_LuaState,"set_solid",LuaBinding<l_set_solid>);
    lua_register(g_LuaState,"respawn",LuaBinding<l_respawn>);
    lua_register(g_LuaState,"mesh_operation",LuaBinding<l_mesh_operation>);
    lua_register(g_LuaState,"gui_text",LuaBinding<l_gui_text>);lua_register(g_LuaState,"gui_visible",LuaBinding<l_gui_visible>);lua_register(g_LuaState,"gui_value",LuaBinding<l_gui_value>);lua_register(g_LuaState,"trigger_contains",LuaBinding<l_trigger_contains>);
    lua_register(g_LuaState,"input_key",LuaBinding<l_input_key>);lua_register(g_LuaState,"game_score",LuaBinding<l_game_score>);lua_register(g_LuaState,"hud_text",LuaBinding<l_hud_text>);lua_register(g_LuaState,"follow_camera",LuaBinding<l_follow_camera>);lua_register(g_LuaState,"restart_game",LuaBinding<l_restart_game>);
    InstallLuaryxApi(g_LuaState);
}

static void ShutdownLuaState() {
    if (g_LuaState) {
        g_LuaBudget.Remaining=1000000;g_LuaBudget.Exhausted=false;
        lua_sethook(g_LuaState,LuaInstructionLimit,LUA_MASKCOUNT,1000);
        g_LuaClosing=true;lua_close(g_LuaState);g_LuaClosing=false;
        g_LuaState = nullptr;
    }
}

// Fixes Bug #4 (stack leak on return values) and Bug #5 (crash on non-string Lua error like error({}))
static int LuaTraceback(lua_State* L) {
    const char* text=lua_tostring(L,1);luaL_traceback(L,L,text?text:"Non-string Lua error",1);return 1;
}
static void ExecuteLuaScript(const char* script) {
    if (!g_LuaState) {
        InitLuaState();
    }
    AppendConsole("> Running Lua Script...\n");
    LuaStackGuard guard(g_LuaState);
    ClearUpdateCallback(g_LuaState);
    LuaExecutionGuard execution(g_LuaState);
    lua_pushcfunction(g_LuaState,LuaTraceback);int handler=lua_gettop(g_LuaState);
    int status=luaL_loadbufferx(g_LuaState,script,std::strlen(script),"script","t");
    if(status==LUA_OK)status=lua_pcall(g_LuaState,0,LUA_MULTRET,handler);
    if (status != LUA_OK) {
        ClearUpdateCallback(g_LuaState);
        const std::string err = LuaErrorText(g_LuaState);
        g_LastLuaError=err;if(g_PhysicsRunning){g_DebugPaused=true;g_SimulationRunning=false;}
        AppendConsole(std::string("Lua Error: ") + err + "\n");
    }
}

static void UpdateLuaScript(float dt) {
    if (!g_LuaState || !g_SimulationRunning) return;
    LuaStackGuard guard(g_LuaState);
    lua_pushcfunction(g_LuaState,LuaTraceback);int handler=lua_gettop(g_LuaState);
    PushUpdateCallback(g_LuaState);
    if (lua_isfunction(g_LuaState, -1)) {
        LuaExecutionGuard execution(g_LuaState);
        lua_pushnumber(g_LuaState, dt);
        if (lua_pcall(g_LuaState, 1, 0, handler) != LUA_OK) {
            const std::string err = LuaErrorText(g_LuaState);
            AppendConsole(std::string("Lua on_update Error: ") + err + "\n");
            g_LastLuaError=err;if(g_PhysicsRunning)g_DebugPaused=true;
            g_SimulationRunning = false; // pause on runtime error to prevent log spam
        }
    }
}

static void DispatchGameEvents(bool stepping=false) {
    // Move queues first: callbacks may delete/reorder objects or queue a restart.
    auto triggers=std::move(g_TriggerEvents);g_TriggerEvents.clear();auto clicks=std::move(g_GuiClicks);g_GuiClicks.clear();
    auto invoke=[&](const char* name,const TriggerEvent* event,const std::string* click){
        if(!g_LuaState||!g_SimulationRunning||(g_DebugPaused&&!stepping))return;
        LuaStackGuard stack(g_LuaState);LuaExecutionGuard execution(g_LuaState);
        lua_pushcfunction(g_LuaState,LuaTraceback);int handler=lua_gettop(g_LuaState);
        lua_pushglobaltable(g_LuaState);lua_pushstring(g_LuaState,name);lua_rawget(g_LuaState,-2);lua_remove(g_LuaState,-2);
        if(!lua_isfunction(g_LuaState,-1))return;
        int args=1;
        if(event){int zone=-1,actor=-1;for(size_t i=0;i<g_Objects.size();++i){if(g_Objects[i].Id==event->Zone)zone=int(i);if(g_Objects[i].Id==event->Actor)actor=int(i);}if(zone<0||actor<0)return;
            lua_pushstring(g_LuaState,event->Event.c_str());lua_pushinteger(g_LuaState,zone);lua_pushinteger(g_LuaState,actor);args=3;
        }else lua_pushlstring(g_LuaState,click->data(),click->size());
        if(lua_pcall(g_LuaState,args,0,handler)!=LUA_OK){g_LastLuaError=LuaErrorText(g_LuaState);AppendConsole(std::string(name)+": "+g_LastLuaError+"\n");g_DebugPaused=true;g_SimulationRunning=false;}
    };
    for(const auto& event:triggers)invoke("on_trigger",&event,nullptr);
    for(const auto& click:clicks)if(FindGameWidget(click))invoke("on_gui_click",nullptr,&click);
}

// -----------------------------------------------------------------------------
// 3D Primitive Rendering (with directional face shading based on object color)
// -----------------------------------------------------------------------------
static void SetShadedColor(const float baseColor[3], float shadeFactor) {
    glColor3f(
        std::min(1.0f, baseColor[0] * shadeFactor),
        std::min(1.0f, baseColor[1] * shadeFactor),
        std::min(1.0f, baseColor[2] * shadeFactor)
    );
}

static void RenderCube(const float color[3]) {
    glBegin(GL_QUADS);
    // Top face (brightest)
    SetShadedColor(color, 1.10f);
    glVertex3f(-0.5f,  0.5f, -0.5f);
    glVertex3f(-0.5f,  0.5f,  0.5f);
    glVertex3f( 0.5f,  0.5f,  0.5f);
    glVertex3f( 0.5f,  0.5f, -0.5f);
    // Front face
    SetShadedColor(color, 0.95f);
    glVertex3f(-0.5f, -0.5f,  0.5f);
    glVertex3f( 0.5f, -0.5f,  0.5f);
    glVertex3f( 0.5f,  0.5f,  0.5f);
    glVertex3f(-0.5f,  0.5f,  0.5f);
    // Right face
    SetShadedColor(color, 0.82f);
    glVertex3f( 0.5f, -0.5f, -0.5f);
    glVertex3f( 0.5f,  0.5f, -0.5f);
    glVertex3f( 0.5f,  0.5f,  0.5f);
    glVertex3f( 0.5f, -0.5f,  0.5f);
    // Left face
    SetShadedColor(color, 0.72f);
    glVertex3f(-0.5f, -0.5f, -0.5f);
    glVertex3f(-0.5f, -0.5f,  0.5f);
    glVertex3f(-0.5f,  0.5f,  0.5f);
    glVertex3f(-0.5f,  0.5f, -0.5f);
    // Back face
    SetShadedColor(color, 0.65f);
    glVertex3f(-0.5f, -0.5f, -0.5f);
    glVertex3f(-0.5f,  0.5f, -0.5f);
    glVertex3f( 0.5f,  0.5f, -0.5f);
    glVertex3f( 0.5f, -0.5f, -0.5f);
    // Bottom face (darkest)
    SetShadedColor(color, 0.50f);
    glVertex3f(-0.5f, -0.5f, -0.5f);
    glVertex3f( 0.5f, -0.5f, -0.5f);
    glVertex3f( 0.5f, -0.5f,  0.5f);
    glVertex3f(-0.5f, -0.5f,  0.5f);
    glEnd();
}

static void RenderPyramid(const float color[3]) {
    glBegin(GL_TRIANGLES);
    // Front
    SetShadedColor(color, 1.00f);
    glVertex3f( 0.0f,  0.5f,  0.0f);
    glVertex3f(-0.5f, -0.5f,  0.5f);
    glVertex3f( 0.5f, -0.5f,  0.5f);
    // Right
    SetShadedColor(color, 0.85f);
    glVertex3f( 0.0f,  0.5f,  0.0f);
    glVertex3f( 0.5f, -0.5f,  0.5f);
    glVertex3f( 0.5f, -0.5f, -0.5f);
    // Back
    SetShadedColor(color, 0.70f);
    glVertex3f( 0.0f,  0.5f,  0.0f);
    glVertex3f( 0.5f, -0.5f, -0.5f);
    glVertex3f(-0.5f, -0.5f, -0.5f);
    // Left
    SetShadedColor(color, 0.78f);
    glVertex3f( 0.0f,  0.5f,  0.0f);
    glVertex3f(-0.5f, -0.5f, -0.5f);
    glVertex3f(-0.5f, -0.5f,  0.5f);
    glEnd();

    // Base quad
    glBegin(GL_QUADS);
    SetShadedColor(color, 0.50f);
    glVertex3f(-0.5f, -0.5f, -0.5f);
    glVertex3f( 0.5f, -0.5f, -0.5f);
    glVertex3f( 0.5f, -0.5f,  0.5f);
    glVertex3f(-0.5f, -0.5f,  0.5f);
    glEnd();
}

static void RenderSphere(const float color[3], int rings = 14, int sectors = 20) {
    const float radius = 0.5f;
    for (int r = 0; r < rings; ++r) {
        float theta1 = (float)r / rings * PI;
        float theta2 = (float)(r + 1) / rings * PI;
        glBegin(GL_QUAD_STRIP);
        for (int s = 0; s <= sectors; ++s) {
            float phi = (float)s / sectors * 2.0f * PI;
            float x1 = std::sin(theta1) * std::cos(phi);
            float y1 = std::cos(theta1);
            float z1 = std::sin(theta1) * std::sin(phi);

            float x2 = std::sin(theta2) * std::cos(phi);
            float y2 = std::cos(theta2);
            float z2 = std::sin(theta2) * std::sin(phi);

            float shade = 0.55f + 0.50f * (0.5f * (y1 + 1.0f));
            SetShadedColor(color, shade);
            glVertex3f(x1 * radius, y1 * radius, z1 * radius);
            glVertex3f(x2 * radius, y2 * radius, z2 * radius);
        }
        glEnd();
    }
}

static void RenderCylinder(const float color[3], int segments = 20) {
    const float radius = 0.5f;
    const float halfH  = 0.5f;

    // Side surface
    glBegin(GL_QUAD_STRIP);
    for (int i = 0; i <= segments; ++i) {
        float angle = (float)i / segments * 2.0f * PI;
        float x = std::cos(angle) * radius;
        float z = std::sin(angle) * radius;
        float shade = 0.65f + 0.35f * (0.5f * (std::cos(angle) + 1.0f));
        SetShadedColor(color, shade);
        glVertex3f(x,  halfH, z);
        glVertex3f(x, -halfH, z);
    }
    glEnd();

    // Top cap
    glBegin(GL_TRIANGLE_FAN);
    SetShadedColor(color, 1.08f);
    glVertex3f(0.0f, halfH, 0.0f);
    for (int i = 0; i <= segments; ++i) {
        float angle = (float)i / segments * 2.0f * PI;
        glVertex3f(std::cos(angle) * radius, halfH, -std::sin(angle) * radius);
    }
    glEnd();

    // Bottom cap
    glBegin(GL_TRIANGLE_FAN);
    SetShadedColor(color, 0.50f);
    glVertex3f(0.0f, -halfH, 0.0f);
    for (int i = 0; i <= segments; ++i) {
        float angle = (float)i / segments * 2.0f * PI;
        glVertex3f(std::cos(angle) * radius, -halfH, std::sin(angle) * radius);
    }
    glEnd();
}

static void RenderPlane(const float color[3]) {
    glBegin(GL_QUADS);
    SetShadedColor(color, 1.0f);
    glVertex3f(-0.5f, 0.0f, -0.5f);
    glVertex3f(-0.5f, 0.0f,  0.5f);
    glVertex3f( 0.5f, 0.0f,  0.5f);
    glVertex3f( 0.5f, 0.0f, -0.5f);
    glEnd();
}

static void RenderSelectionBox() {
    const float s = 0.53f;
    glLineWidth(2.0f);
    glColor3f(1.0f, 0.85f, 0.1f);
    glBegin(GL_LINES);
    // Bottom rectangle
    glVertex3f(-s, -s, -s); glVertex3f( s, -s, -s);
    glVertex3f( s, -s, -s); glVertex3f( s, -s,  s);
    glVertex3f( s, -s,  s); glVertex3f(-s, -s,  s);
    glVertex3f(-s, -s,  s); glVertex3f(-s, -s, -s);
    // Top rectangle
    glVertex3f(-s,  s, -s); glVertex3f( s,  s, -s);
    glVertex3f( s,  s, -s); glVertex3f( s,  s,  s);
    glVertex3f( s,  s,  s); glVertex3f(-s,  s,  s);
    glVertex3f(-s,  s,  s); glVertex3f(-s,  s, -s);
    // Vertical pillars
    glVertex3f(-s, -s, -s); glVertex3f(-s,  s, -s);
    glVertex3f( s, -s, -s); glVertex3f( s,  s, -s);
    glVertex3f( s, -s,  s); glVertex3f( s,  s,  s);
    glVertex3f(-s, -s,  s); glVertex3f(-s,  s,  s);
    glEnd();
    glLineWidth(1.0f);
}

static void RenderAxesGizmo(float length = 1.2f) {
    glLineWidth(2.5f);
    glBegin(GL_LINES);
    // X Axis (Red)
    glColor3f(0.95f, 0.25f, 0.25f);
    glVertex3f(0.0f, 0.0f, 0.0f);
    glVertex3f(length, 0.0f, 0.0f);
    // Y Axis (Green)
    glColor3f(0.25f, 0.95f, 0.25f);
    glVertex3f(0.0f, 0.0f, 0.0f);
    glVertex3f(0.0f, length, 0.0f);
    // Z Axis (Blue)
    glColor3f(0.25f, 0.55f, 0.95f);
    glVertex3f(0.0f, 0.0f, 0.0f);
    glVertex3f(0.0f, 0.0f, length);
    glEnd();
    glLineWidth(1.0f);
}

static void RenderGrid(float distance,const float target[3]) {
    StudioGridPlan plan=StudioPlanGrid(distance,target[0],target[2],g_Preferences.GridStep,g_Preferences.AdaptiveGrid);
    glBegin(GL_LINES);
    for(int level=0;level<12;++level){float step=plan.Step*std::pow(10.0f,float(level)),extent=step*plan.Lines;
        float cx=std::floor(target[0]/step)*step,cz=std::floor(target[2]/step)*step;
        for(int i=-plan.Lines;i<=plan.Lines;++i){float x=cx+i*step,z=cz+i*step;float shade=i%10==0?.34f:.23f;glColor3f(shade,shade,shade+.025f);
            glVertex3f(x,0,cz-extent);glVertex3f(x,0,cz+extent);glVertex3f(cx-extent,0,z);glVertex3f(cx+extent,0,z);}
        if(extent>g_Preferences.FarClip*2)break;
    }glEnd();
}

static int ExportAccessor(tinygltf::Model& model,const void* data,size_t bytes,size_t count,int component,int type,int target,const std::vector<double>& lo={},const std::vector<double>& hi={}) {
    auto& binary=model.buffers[0].data;
    while(binary.size()%4)binary.push_back(0);
    tinygltf::BufferView view;view.buffer=0;view.byteOffset=binary.size();view.byteLength=bytes;view.target=target;
    size_t offset=binary.size();binary.resize(offset+bytes);std::memcpy(binary.data()+offset,data,bytes);
    int viewIndex=int(model.bufferViews.size());model.bufferViews.push_back(view);
    tinygltf::Accessor accessor;accessor.bufferView=viewIndex;accessor.componentType=component;accessor.type=type;accessor.count=count;
    accessor.minValues=lo;accessor.maxValues=hi;
    model.accessors.push_back(accessor);return int(model.accessors.size())-1;
}

#include "src/io/scene_assets.h"

static tinygltf::Model BuildGLBModel(const std::vector<GameObject>& objects,std::string& report) {
        size_t decodedBytes=0;
        tinygltf::Model model;model.asset.version="2.0";model.asset.generator=LUNORYX_NAME " " LUNORYX_VERSION;model.buffers.emplace_back();tinygltf::Scene scene;scene.name="Lunoryx Scene";std::map<std::vector<unsigned char>,int> exportedTextures;
        for(const auto& object:objects){if(!object.Visible)continue;auto data=Model::FromObject(object);if(data.Positions.empty()||data.Faces.empty()){report+="Skipped empty object: "+object.Name+"\n";continue;}Model::Check(data);if(data.Normals.size()!=data.Positions.size())Model::Triangulate(data);
            std::vector<double> low={data.Positions[0],data.Positions[1],data.Positions[2]},high=low;for(size_t i=0;i<data.Positions.size();i+=3)for(int k=0;k<3;++k){low[k]=std::min(low[k],double(data.Positions[i+k]));high[k]=std::max(high[k],double(data.Positions[i+k]));}
            int positions=ExportAccessor(model,data.Positions.data(),data.Positions.size()*4,data.Positions.size()/3,TINYGLTF_COMPONENT_TYPE_FLOAT,TINYGLTF_TYPE_VEC3,TINYGLTF_TARGET_ARRAY_BUFFER,low,high);
            int normals=ExportAccessor(model,data.Normals.data(),data.Normals.size()*4,data.Normals.size()/3,TINYGLTF_COMPONENT_TYPE_FLOAT,TINYGLTF_TYPE_VEC3,TINYGLTF_TARGET_ARRAY_BUFFER);
            int uv=data.UV.empty()?-1:ExportAccessor(model,data.UV.data(),data.UV.size()*4,data.UV.size()/2,TINYGLTF_COMPONENT_TYPE_FLOAT,TINYGLTF_TYPE_VEC2,TINYGLTF_TARGET_ARRAY_BUFFER);
            int colors=data.Colors.empty()?-1:ExportAccessor(model,data.Colors.data(),data.Colors.size()*4,data.Colors.size()/3,TINYGLTF_COMPONENT_TYPE_FLOAT,TINYGLTF_TYPE_VEC3,TINYGLTF_TARGET_ARRAY_BUFFER);
            std::map<uint32_t,std::vector<uint32_t>> groups;size_t triangle=0;for(size_t face=0;face<data.Faces.size();++face){uint32_t slot=data.FaceMaterials.empty()?0:data.FaceMaterials[face];auto& indices=groups[slot];for(size_t t=0;t+2<data.Faces[face].size();++t,++triangle)indices.insert(indices.end(),data.Indices.begin()+triangle*3,data.Indices.begin()+triangle*3+3);}
            tinygltf::Mesh mesh;mesh.name=object.Name;
            for(const auto& group:groups){StudioMaterial fallback;std::copy(object.Color,object.Color+3,fallback.Color);fallback.Metallic=object.Metallic;fallback.Roughness=object.Roughness;const auto& source=group.first<object.Materials.size()?object.Materials[group.first]:fallback;
                tinygltf::Material material;material.name=source.Name;material.doubleSided=object.Type==MeshType::Plane;material.pbrMetallicRoughness.baseColorFactor={source.Color[0],source.Color[1],source.Color[2],1};if(!object.Materials.empty())for(int k=0;k<3;++k)material.pbrMetallicRoughness.baseColorFactor[k]*=object.Color[k];material.pbrMetallicRoughness.metallicFactor=source.Metallic;material.pbrMetallicRoughness.roughnessFactor=source.Roughness;
                if(!source.Texture.empty()||!source.Image.empty()){auto key=MaterialImageBytes(source);auto cached=exportedTextures.find(key);if(cached!=exportedTextures.end())material.pbrMetallicRoughness.baseColorTexture.index=cached->second;else{auto decoded=DecodeMaterialImage(source);auto encoded=EncodeImage(decoded);auto& binary=model.buffers[0].data;while(binary.size()%4)binary.push_back(0);tinygltf::BufferView imageView;imageView.buffer=0;imageView.byteOffset=binary.size();imageView.byteLength=encoded.size();binary.insert(binary.end(),encoded.begin(),encoded.end());tinygltf::Image image;image.bufferView=int(model.bufferViews.size());image.mimeType="image/png";model.bufferViews.push_back(imageView);tinygltf::Texture texture;texture.source=int(model.images.size());decodedBytes+=image.image.size();if(decodedBytes>128*1024*1024)throw std::runtime_error("GLB decoded image budget exceeded");model.images.push_back(std::move(image));int index=int(model.textures.size());exportedTextures.emplace(std::move(key),index);material.pbrMetallicRoughness.baseColorTexture.index=index;model.textures.push_back(texture);}}
                tinygltf::Primitive primitive;primitive.attributes["POSITION"]=positions;primitive.attributes["NORMAL"]=normals;if(uv>=0)primitive.attributes["TEXCOORD_0"]=uv;if(colors>=0)primitive.attributes["COLOR_0"]=colors;primitive.mode=TINYGLTF_MODE_TRIANGLES;primitive.material=int(model.materials.size());model.materials.push_back(std::move(material));primitive.indices=ExportAccessor(model,group.second.data(),group.second.size()*4,group.second.size(),TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT,TINYGLTF_TYPE_SCALAR,TINYGLTF_TARGET_ELEMENT_ARRAY_BUFFER);mesh.primitives.push_back(std::move(primitive));
            }
            tinygltf::Node node;node.name=object.Name;node.mesh=int(model.meshes.size());node.translation={object.Position[0],object.Position[1],object.Position[2]};node.scale={object.Scale[0],object.Scale[1],object.Scale[2]};node.rotation=EulerDegreesToQuaternion(object.Rotation[0],object.Rotation[1],object.Rotation[2]);scene.nodes.push_back(int(model.nodes.size()));model.nodes.push_back(std::move(node));model.meshes.push_back(std::move(mesh));
        }
        if(model.buffers[0].data.empty())model.buffers.clear();
        model.scenes.push_back(scene);model.defaultScene=0;
        return model;
}
static bool ExportGLBLocal(const std::vector<GameObject>& objects,const std::string& filename,std::string& report) {
    try {
        if(filename.empty()||filename.find('\0')!=std::string::npos)return false;
        auto model=BuildGLBModel(objects,report);
        std::string temporary;
        try {
            std::unique_ptr<std::FILE,int(*)(std::FILE*)> file(OpenTemporaryAsset(filename,temporary),std::fclose);if(!file)return false;
            bool result=false;{BinaryOutputBuffer buffer(file.get());std::ostream output(&buffer);tinygltf::TinyGLTF writer;result=writer.WriteGltfSceneToStream(&model,output,false,true);output.flush();result=result&&output.good();}
            if(std::fclose(file.release())!=0||!result)throw std::runtime_error("Cannot finish GLB output");
            ReplaceAssetFile(temporary,filename);return true;
        }catch(...){if(!temporary.empty())RemoveAssetFile(temporary);throw;}

    }catch(const std::exception& error){report+=std::string("GLB export failed: ")+error.what()+"\n";return false;}
}

#include "src/render/material_render.h"
#include "src/editor/editor_audio.h"
#include "src/editor/editor_ui.h"
#include "src/scripting/model_worker.h"
#include "src/scripting/export_worker.h"
#include "src/scripting/csharp_bridge.h"
#include "src/platform/native_dialog.h"
#include "src/editor/project_workspace.h"
#include "src/platform/mac_game_bundle.h"
#include "src/runtime/game_runtime.h"
#include "src/render/render_showcase.h"
#include "src/examples/example_game.h"
#include "src/scripting/studio_mcp.h"
#include "tests/gizmo_smoke.h"
#include "tests/game_smoke.h"
#include "tests/runtime_smoke.h"
#include "tests/selection_smoke.h"
#include "tests/game_gui_smoke.h"
#include "assets/logo_data.h"
#include "src/editor/editor_font.h"

int main(int argc, char* argv[]) {
#ifdef _WIN32
    std::vector<std::string> arguments;std::vector<char*> pointers;int wideCount=0;LPWSTR* wide=CommandLineToArgvW(GetCommandLineW(),&wideCount);if(wide){for(int i=0;i<wideCount;++i){int n=WideCharToMultiByte(CP_UTF8,0,wide[i],-1,nullptr,0,nullptr,nullptr);std::string value(size_t(n),' ');WideCharToMultiByte(CP_UTF8,0,wide[i],-1,&value[0],n,nullptr,nullptr);value.resize(size_t(n-1));arguments.push_back(std::move(value));}LocalFree(wide);for(auto& value:arguments)pointers.push_back(&value[0]);pointers.push_back(nullptr);argc=wideCount;argv=pointers.data();}
#endif
    g_ModelWorkerReady=true;if(argc>1&&std::strcmp(argv[1],"--export-worker")==0){SetNativeWorkerLimits();return RunNativeExportWorker();}
    if(argc>1&&std::strcmp(argv[1],"--model-worker")==0){SetNativeWorkerLimits();return RunNativeModelWorker();}
    try {
      (void)PackageAuth::KeyFile(); // Install active-key protection for every editor write path.
      int output=1;
      for(int input=1;input<argc;++input){
        if(std::strcmp(argv[input],"--package-key-file")==0){
          if(input+1>=argc)throw std::runtime_error("--package-key-file requires a local key path");
          PackageAuth::Configure(argv[++input]);
        }else argv[output++]=argv[input];
      }
      argc=output;argv[argc]=nullptr;
      if(argc>1&&std::strcmp(argv[1],"--generate-package-key")==0){
        if(argc!=3)throw std::runtime_error("Use --generate-package-key <new local file>");
        PackageAuth::GenerateKeyFile(argv[2]);std::cout<<"Created an owner-only package key file; keep it outside projects and distributions\n";return 0;
      }
    }catch(const std::exception& error){std::cerr<<error.what()<<"\n";return 1;}
    try{std::map<std::string,std::vector<unsigned char>> assets;g_PlayerMode=GamePackage::Read(GamePackage::ExecutablePath(),assets);
#ifdef __APPLE__
    if(!g_PlayerMode){auto package=NormalizePath(PathDirectory(GamePackage::ExecutablePath())+"/../Resources/Game.lnx");if(AssetExists(package)){g_PlayerMode=GamePackage::Read(package,assets);if(!g_PlayerMode)throw std::runtime_error("Missing authenticated game package");}}
#endif
    if(g_PlayerMode)VirtualAssets()=std::move(assets);}catch(const std::exception& e){if(argc>1&&std::strcmp(argv[1],"--verify-package")==0)std::cerr<<e.what()<<"\n";else SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"Lunoryx - invalid game package",e.what(),nullptr);return 1;}
    if(argc>1&&std::strcmp(argv[1],"--verify-package")==0){
      if(!g_PlayerMode&&argc==3){try{std::map<std::string,std::vector<unsigned char>> inspected;if(!GamePackage::Read(argv[2],inspected))return 2;}catch(const std::exception& error){std::cerr<<error.what()<<"\n";return 1;}}
      else if(!g_PlayerMode)return 2;
      std::cout<<"PASS: authenticated game package, manifest and resource ranges\n";return 0;
    }
    if(!g_PlayerMode&&argc>=3&&std::strcmp(argv[1],"--create-example")==0){InitializeStudio();InitLuaState();CreateSampleGame();bool ok=SaveStudioProject(argv[2]);ShutdownLuaState();return ok?0:1;}
    if(!g_PlayerMode&&argc>=4&&std::strcmp(argv[1],"--build-game")==0){InitializeStudio();InitLuaState();bool ok=LoadStudioProject(argv[2])&&BuildStudioGame(argv[3],argc>4?argv[4]:"");if(!ok)std::cerr<<g_ConsoleOutput;ShutdownLuaState();return ok?0:1;}

    if(!g_PlayerMode&&argc>1&&std::strcmp(argv[1],"--mcp")==0){for(int i=2;i<argc;++i){if(std::strcmp(argv[i],"--allow-write")==0)g_McpCanWrite=true;if(std::strcmp(argv[i],"--allow-lua")==0)g_McpCanRun=true;}return RunStudioMcp();}
    SDL_SetHint("SDL_WINDOWS_DPI_AWARENESS","permonitorv2");
    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_GAMECONTROLLER) != 0) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"Lunoryx - SDL initialization failed",SDL_GetError(),nullptr);
        return 1;
    }

    const char* glsl_version = "#version 120";
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);

    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

    SDL_WindowFlags window_flags = (SDL_WindowFlags)(SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if(g_PlayerMode)window_flags=SDL_WindowFlags(window_flags|SDL_WINDOW_HIDDEN);
    SDL_Window* window = SDL_CreateWindow(LUNORYX_WINDOW_TITLE, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1360, 800, window_flags);
    if (!window) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"Lunoryx - Window creation failed",SDL_GetError(),nullptr);
        SDL_Quit();
        return 1;
    }

    SDL_GLContext gl_context = SDL_GL_CreateContext(window);
    if (!gl_context) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"Lunoryx - OpenGL initialization failed",SDL_GetError(),window);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    SDL_GL_MakeCurrent(window, gl_context);
    SDL_GL_SetSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.IniFilename=nullptr; // Built-in layout; no external configuration is required.

    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.FrameRounding = 4.0f;
    style.TabRounding=5;style.WindowPadding=ImVec2(10,8);
    style.Colors[ImGuiCol_WindowBg]=ImVec4(.055f,.072f,.105f,1);
    style.Colors[ImGuiCol_Header]=ImVec4(.10f,.28f,.34f,1);
    style.Colors[ImGuiCol_HeaderHovered]=ImVec4(.13f,.4f,.46f,1);
    style.Colors[ImGuiCol_Button]=ImVec4(.10f,.24f,.3f,1);
    style.Colors[ImGuiCol_ButtonHovered]=ImVec4(.13f,.38f,.44f,1);
    style.Colors[ImGuiCol_CheckMark]=ImVec4(.4f,.9f,.9f,1);
    style.WindowRounding = 5.0f;

    ImGui_ImplSDL2_InitForOpenGL(window, gl_context);
    ImGui_ImplOpenGL3_Init(glsl_version);

    if(!g_ViewportTarget.Initialize()) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"Lunoryx","OpenGL framebuffer support is required. Please update your GPU driver.",window);
        g_ViewportTarget.Destroy();ImGui_ImplOpenGL3_Shutdown();ImGui_ImplSDL2_Shutdown();ImGui::DestroyContext();SDL_GL_DeleteContext(gl_context);SDL_DestroyWindow(window);SDL_Quit();return 1;
    }
    int logoWidth=0,logoHeight=0,channels=0;
    unsigned char* logo=stbi_load_from_memory(kLogoPng,int(sizeof(kLogoPng)),&logoWidth,&logoHeight,&channels,4);
    if(logo&&!g_PlayerMode) {
        SDL_Surface* icon=SDL_CreateRGBSurfaceWithFormatFrom(logo,logoWidth,logoHeight,32,logoWidth*4,SDL_PIXELFORMAT_RGBA32);
        if(icon){SDL_SetWindowIcon(window,icon);SDL_FreeSurface(icon);}
        glGenTextures(1,&g_LogoTexture);glBindTexture(GL_TEXTURE_2D,g_LogoTexture);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,logoWidth,logoHeight,0,GL_RGBA,GL_UNSIGNED_BYTE,logo);glBindTexture(GL_TEXTURE_2D,0);stbi_image_free(logo);
    }
    if(logo&&g_PlayerMode)stbi_image_free(logo);
    if(!g_PlayerMode){char* preferenceDirectory=SDL_GetPrefPath("Lunoryx","Studio-v02");if(preferenceDirectory){g_PreferencesPath=std::string(preferenceDirectory)+"settings.json";SDL_free(preferenceDirectory);}LoadEditorPreferences();SDL_GL_SetSwapInterval(g_Preferences.VSync?1:0);if(g_Preferences.Theme==1)ImGui::StyleColorsLight();}
    InitializeStudio();
    g_Studio.Snap=g_Preferences.MoveSnap;g_Studio.TransformSnap=g_Preferences.SnapEnabled;g_Studio.LocalTransform=g_Preferences.LocalTransform;
    InitLuaState();
    if(g_PlayerMode){if(!LoadStudioProject("/__lunoryx_bundle__/project.lunoryx")){SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"Cannot load game",g_ConsoleOutput.c_str(),window);return 1;}SDL_SetWindowTitle(window,g_Game.Title.c_str());
      SDL_SetWindowSize(window,g_Game.Width,g_Game.Height);SDL_SetWindowResizable(window,g_Game.Resizable?SDL_TRUE:SDL_FALSE);SDL_GL_SetSwapInterval(g_Game.VSync?1:0);
      if(g_Game.WindowMode==1&&SDL_SetWindowFullscreen(window,SDL_WINDOW_FULLSCREEN_DESKTOP)!=0)AppendConsole(std::string("Fullscreen unavailable: ")+SDL_GetError()+"\n");
      try{auto bytes=(g_Game.IconData.empty()?ReadGameIcon(g_Game.IconPath):ValidateGameIcon(g_Game.IconData));if(!bytes.empty()){int w=0,h=0,c=0;auto* pixels=stbi_load_from_memory(bytes.data(),int(bytes.size()),&w,&h,&c,4);if(pixels){auto* icon=SDL_CreateRGBSurfaceWithFormatFrom(pixels,w,h,32,w*4,SDL_PIXELFORMAT_RGBA32);if(icon){SDL_SetWindowIcon(window,icon);SDL_FreeSurface(icon);}stbi_image_free(pixels);}}}catch(const std::exception& e){AppendConsole(std::string("Game icon: ")+e.what()+"\n");}
      if(HasManagedScripts()){try{PrepareManagedRuntime();g_CSharpTrusted=true;}catch(const std::exception& error){SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"C# runtime",error.what(),window);return 1;}}
      SDL_ShowWindow(window);StartSimulation();}
    else if(TestEnvironment("TEST_TIMEOUT"))ExecuteLuaScript(g_ScriptBuffer);
    else g_Objects.clear();
    g_ShowProjectPicker=!g_PlayerMode&&!TestEnvironment("TEST_TIMEOUT");
    LoadRecentProjects();
    if(!g_PlayerMode)g_SimulationRunning=false;
    g_ObjectHistory.Capture(g_Objects);g_SavedDocumentHash=CompleteDocumentHash();
    if(argc>1&&std::strcmp(argv[1],"--report-modeling")==0){
        g_Objects.clear();GameObject box("Beveled mesh");auto mesh=Model::FromObject(box);Model::Polygonize(mesh);Model::ToObject(box,mesh);StudioModifier bevel;bevel.Type=StudioModifier::Bevel;bevel.Amount=.12f;Model::AddModifier(box,bevel);box.Position[0]=-1.3f;box.Position[1]=.6f;box.Color[0]=.2f;box.Color[1]=.75f;box.Color[2]=.9f;box.Selected=true;g_Objects.push_back(box);
        GameObject a("Boolean A"),b("Boolean B");b.Position[0]=.4f;b.Position[1]=.4f;auto result=Model::Boolean(a,b,1);result.Name="Boolean Difference";result.Position[0]=1.2f;result.Position[1]=.6f;g_Objects.push_back(result);g_SelectedObjectIndex=0;
    }


    if(argc>1&&std::strcmp(argv[1],"--report-uv")==0){
        g_Objects.clear();GameObject box("UV checker material");auto mesh=Model::FromObject(box);Model::Unwrap(mesh);Model::ToObject(box,mesh);StudioMaterial material;tinygltf::Image image;image.width=image.height=64;image.component=4;image.bits=8;image.image.resize(64*64*4);for(int y=0;y<64;++y)for(int x=0;x<64;++x){int i=(y*64+x)*4;bool check=(x/8+y/8)%2;image.image[i]=check?40:225;image.image[i+1]=check?150:225;image.image[i+2]=check?180:225;image.image[i+3]=255;}material.Image=EncodeImage(image);box.Materials.push_back(material);box.Color[0]=box.Color[1]=box.Color[2]=1;box.Scale[0]=box.Scale[1]=box.Scale[2]=2;box.Position[1]=1;box.Selected=true;g_Objects.push_back(box);g_SelectedObjectIndex=0;g_ShowUV=true;g_ReportUV=true;ClearConsole();AppendConsole("UV: xatlas automatic charts, packed islands and embedded checker texture.\n");
    }
    if(argc>1&&std::strcmp(argv[1],"--report-game-build")==0){CreateSampleGame();g_ShowBuild=true;}
    if(argc>1&&std::strcmp(argv[1],"--report-game-ui")==0){CreateSampleGame();g_ShowBuild=g_ShowGUI=true;GameWidget panel;panel.Text="";panel.Type=2;panel.Id="panel";panel.X=.04f;panel.Y=.06f;panel.Width=.4f;panel.Height=.34f;g_Game.Widgets.push_back(panel);GameWidget message;message.Id="message";message.Text="Gem Trail / Новая игра";message.X=.06f;message.Y=.08f;message.Width=.35f;g_Game.Widgets.push_back(message);GameWidget button;button.Type=1;button.Id="restart";button.Text="Play again";button.X=.06f;button.Y=.23f;g_Game.Widgets.push_back(button);g_SelectedWidget=2;}
    if(argc>1&&std::strcmp(argv[1],"--report-animation")==0){CreateSampleGame();g_ShowAnimation=true;g_ShowDebug=true;g_Studio.ShowDocs=true;g_Preferences.DocsLanguage=1;}
    if(argc>1&&std::strcmp(argv[1],"--report-rendering")==0)CreateRenderShowcase();
    if(argc>1&&std::strcmp(argv[1],"--report-nodes")==0)CreateNodeShowcase();
    if(argc>1&&std::strcmp(argv[1],"--report-sculpt")==0)CreateSculptShowcase();
    const char* renderPreset=std::getenv("LUNORYX_RENDER_PRESET");
    if(renderPreset){
      if(!std::strcmp(renderPreset,"office")){g_Preferences.RenderQuality=0;g_Preferences.RenderScale=.75f;}
      else if(!std::strcmp(renderPreset,"balanced")){g_Preferences.RenderQuality=1;g_Preferences.RenderScale=1;}
      else if(!std::strcmp(renderPreset,"quality")){g_Preferences.RenderQuality=2;g_Preferences.RenderScale=1;}
    }
    if(std::getenv("LUNORYX_RENDER_LEGACY"))g_Preferences.CachedRenderer=false;
    const Uint32 start_time = SDL_GetTicks();
    Uint32 lastRecovery=start_time;
    const uint64_t timeout_ms = ParseTestTimeoutMs(TestEnvironment("TEST_TIMEOUT"));

    const char* capturePath=TestEnvironment("LUNORYX_CAPTURE_PATH");
    int captureFrame=0,uiSmokeFrame=0;
    const bool uiSmoke=TestEnvironment("LUNORYX_UI_SMOKE")!=nullptr;
    bool done = false;
    float cameraDistance = 10.0f;
    float cameraAngleX = 25.0f;
    float cameraAngleY = -35.0f;
    float cameraTarget[3] = {0.0f, 1.0f, 0.0f};

    SelectionSmoke selectionSmoke;selectionSmoke.Enabled=TestEnvironment("LUNORYX_SELECTION_SMOKE")!=nullptr;selectionSmoke.Initialize();
    RuntimeSmoke runtimeSmoke;runtimeSmoke.Enabled=TestEnvironment("LUNORYX_RUNTIME_SMOKE")!=nullptr;
    GameGUISmoke guiSmoke;guiSmoke.Enabled=TestEnvironment("LUNORYX_GAME_GUI_SMOKE")!=nullptr;
    GameSmokeTest gameSmoke;gameSmoke.Enabled=TestEnvironment("LUNORYX_GAME_SMOKE")!=nullptr;gameSmoke.CheckWindow(window);
    GizmoSmokeTest gizmoSmoke;gizmoSmoke.Enabled=TestEnvironment("LUNORYX_GIZMO_SMOKE")!=nullptr;gizmoSmoke.Initialize();
    Uint32 lastTicks = SDL_GetTicks();
    bool flyCaptured=false;
    bool historyPending=false,shownDirty=ProjectDirty(),cameraWasPlaying=false;
    float editCameraDistance=0,editCameraPitch=0,editCameraYaw=0,editCameraTarget[3]={};

    while (!done) {
        Uint32 currentTicks = SDL_GetTicks();
        if (timeout_ms > 0 && (uint64_t)(currentTicks - start_time) >= timeout_ms) {
            break;
        }

        if(uiSmoke) {
            ++uiSmokeFrame;
            if(uiSmokeFrame==3||uiSmokeFrame==6){SDL_Event key={};key.type=SDL_KEYDOWN;key.key.keysym.sym=SDLK_F11;SDL_PushEvent(&key);}
            if(uiSmokeFrame==9){NewScript();g_Studio.ShowDocs=true;}
            if(uiSmokeFrame==12){g_Studio.RequestDocument=-2;g_Studio.ResetLayout=true;}
            if(uiSmokeFrame==15){CreateCharacter(g_Objects,"Smoke Player",g_Studio.Character);StartSimulation();}
            if(uiSmokeFrame==18)StopSimulation();
        }
        float dt = (float)(currentTicks - lastTicks) / 1000.0f;
        if (dt > 0.1f) dt = 0.1f;
        if(gameSmoke.Enabled)dt=1.f/60;
        lastTicks = currentTicks;

        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if(event.type==SDL_KEYDOWN||event.type==SDL_TEXTINPUT||event.type==SDL_MOUSEBUTTONUP||event.type==SDL_MOUSEBUTTONDOWN||event.type==SDL_MOUSEMOTION||event.type==SDL_DROPFILE)historyPending=true;
            ImGui_ImplSDL2_ProcessEvent(&event);
            if (event.type == SDL_QUIT)
                {if(g_PlayerMode)done=true;else RequestProjectAction(1);}
            if (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_CLOSE && event.window.windowID == SDL_GetWindowID(window))
                {if(g_PlayerMode)done=true;else RequestProjectAction(1);}

            if(event.type==SDL_DROPFILE){std::string path=event.drop.file?event.drop.file:"";SDL_free(event.drop.file);if(!g_PlayerMode){std::string extension=path.substr(path.find_last_of('.')==std::string::npos?path.size():path.find_last_of('.'));for(char& c:extension)if(c>='A'&&c<='Z')c=char(c-'A'+'a');if(extension==".lunoryx")RequestProjectAction(2,path);else if(extension==".glb")ImportStudioGLB(path);else if(extension==".wav"||extension==".ogg"||extension==".mp3"||extension==".flac")ImportStudioSound(path);}}
            if(event.type==SDL_KEYDOWN&&!event.key.repeat) {
                if(g_PlayerMode&&event.key.keysym.sym==SDLK_ESCAPE)done=true;
                if(g_PlayerMode&&event.key.keysym.sym==SDLK_r)g_RestartGame=true;
                if(event.key.keysym.sym==SDLK_F8){g_Preferences.RenderQuality=(g_Preferences.RenderQuality+1)%3;g_Preferences.RenderScale=g_Preferences.RenderQuality==0?.75f:1.f;}
                if(!g_PlayerMode&&event.key.keysym.sym==SDLK_s&&(event.key.keysym.mod&KMOD_CTRL))SaveCurrentProject();
                if(!g_PlayerMode&&event.key.keysym.sym==SDLK_F11){g_Studio.FullscreenCode=!g_Studio.FullscreenCode;if(g_Studio.FullscreenCode)g_Studio.RequestDocument=g_Studio.ActiveScript;}
                if(!g_PlayerMode&&event.key.keysym.sym==SDLK_F5&&g_Studio.Scripts[g_Studio.ActiveScript].Open)RunStudioScript(size_t(g_Studio.ActiveScript));
                if(!g_PlayerMode&&!g_ModelBusy&&event.key.keysym.sym==SDLK_F6){if(g_PhysicsRunning)StopSimulation();else StartSimulation();}
            }
            bool flyEnabled=!g_PlayerMode&&!g_PhysicsRunning&&g_Preferences.FreeFly;
            int lookX=0,lookY=0;SDL_GetMouseState(&lookX,&lookY);
            if(flyEnabled&&event.type==SDL_MOUSEBUTTONDOWN&&event.button.button==SDL_BUTTON_RIGHT&&SceneContains(float(lookX),float(lookY))&&g_Studio.SceneHovered&&!io.WantTextInput){flyCaptured=true;SDL_SetRelativeMouseMode(SDL_TRUE);}
            if((event.type==SDL_MOUSEBUTTONUP&&event.button.button==SDL_BUTTON_RIGHT)||(event.type==SDL_WINDOWEVENT&&event.window.event==SDL_WINDOWEVENT_FOCUS_LOST)||(event.type==SDL_KEYDOWN&&event.key.keysym.sym==SDLK_ESCAPE)||!flyEnabled){if(flyCaptured)SDL_SetRelativeMouseMode(SDL_FALSE);flyCaptured=false;}
            int mouseX=0,mouseY=0;SDL_GetMouseState(&mouseX,&mouseY);
            if ((SceneContains(float(mouseX),float(mouseY))&&g_Studio.SceneHovered)||flyCaptured) {
                if(event.type==SDL_KEYDOWN&&!event.key.repeat&&!io.WantTextInput&&!g_PhysicsRunning&&!flyCaptured){
                    if(event.key.keysym.mod&KMOD_CTRL){if(event.key.keysym.sym==SDLK_z&&g_ObjectHistory.Undo(g_Objects)){g_SelectedObjectIndex=-1;g_SimulationRunning=false;}if(event.key.keysym.sym==SDLK_y&&g_ObjectHistory.Redo(g_Objects)){g_SelectedObjectIndex=-1;g_SimulationRunning=false;}}
                    else if(!(SDL_GetMouseState(nullptr,nullptr)&SDL_BUTTON_RMASK)) {
                      if(event.key.keysym.sym==SDLK_TAB)ToggleModelEdit();
                      if(event.key.keysym.sym>=SDLK_1&&event.key.keysym.sym<=SDLK_3){g_Modeling.Mode=int(event.key.keysym.sym-SDLK_1);g_Modeling.Selected.clear();}
                      if(event.key.keysym.sym==SDLK_b)g_Selection.Tool=1;
                      if(event.key.keysym.sym==SDLK_c)g_Selection.Tool=2;
                      if(event.key.keysym.sym==SDLK_ESCAPE){g_Selection.Tool=0;g_Selection.Dragging=false;}
                      if(event.key.keysym.sym==SDLK_z&&(event.key.keysym.mod&KMOD_ALT))g_Selection.XRay=!g_Selection.XRay;
                      if(event.key.keysym.sym==SDLK_a)SelectAllViewport(event.key.keysym.mod&KMOD_ALT);
                      SDL_Keycode key=event.key.keysym.sym;if(key==SDLK_q)g_Studio.TransformMode=0;if(key==SDLK_w)g_Studio.TransformMode=1;if(key==SDLK_e)g_Studio.TransformMode=2;if(key==SDLK_r)g_Studio.TransformMode=3;if(key==SDLK_q||key==SDLK_w||key==SDLK_e||key==SDLK_r)g_Studio.SculptEnabled=false;}
                }

                if (event.type == SDL_MOUSEWHEEL&&g_Selection.Tool==2&&!flyCaptured)g_Selection.Radius=std::max(5.f,std::min(200.f,g_Selection.Radius+event.wheel.y*3.f));
                else if (event.type == SDL_MOUSEWHEEL) {
                    if(flyEnabled){if(flyCaptured)g_Preferences.FlySpeed=std::max(.1f,std::min(1000.f,g_Preferences.FlySpeed*std::pow(1.2f,float(event.wheel.y))));else StudioFly(cameraTarget,cameraAngleX,cameraAngleY,{0,0,-float(event.wheel.y)},g_Preferences.FlySpeed,.1f);}
                    else {cameraDistance *= std::pow(.85f,event.wheel.y*g_Preferences.ZoomSensitivity/.8f);cameraDistance=std::max(.2f,std::min(g_Preferences.FarClip*.25f,cameraDistance));}
                } else if (event.type == SDL_MOUSEMOTION) {
                    if (event.motion.state & SDL_BUTTON_RMASK) {
                        if(flyEnabled)StudioFreeLook(cameraDistance,cameraAngleX,cameraAngleY,cameraTarget,event.motion.xrel*g_Preferences.OrbitSensitivity,event.motion.yrel*g_Preferences.OrbitSensitivity);
                        else {cameraAngleY=WrapYaw(cameraAngleY+event.motion.xrel*g_Preferences.OrbitSensitivity);cameraAngleX=std::max(-89.f,std::min(89.f,cameraAngleX+event.motion.yrel*g_Preferences.OrbitSensitivity));}
                    } else if (event.motion.state & SDL_BUTTON_MMASK) {
                        cameraTarget[0] -= event.motion.xrel * g_Preferences.PanSensitivity*cameraDistance/10;
                        cameraTarget[1] += event.motion.yrel * g_Preferences.PanSensitivity*cameraDistance/10;
                    }
                }
            }
        }

        if(flyCaptured&&!g_PhysicsRunning&&!io.WantTextInput){const Uint8* keys=SDL_GetKeyboardState(nullptr);
          float boost=(keys[SDL_SCANCODE_LSHIFT]||keys[SDL_SCANCODE_RSHIFT])?4.f:((keys[SDL_SCANCODE_LCTRL]||keys[SDL_SCANCODE_RCTRL])?.25f:1.f);
          StudioFly(cameraTarget,cameraAngleX,cameraAngleY,{float(keys[SDL_SCANCODE_D])-float(keys[SDL_SCANCODE_A]),float(keys[SDL_SCANCODE_E])-float(keys[SDL_SCANCODE_Q]),float(keys[SDL_SCANCODE_S])-float(keys[SDL_SCANCODE_W])},g_Preferences.FlySpeed*boost,dt);
        }
        if(g_RestartGame){g_RestartGame=false;StopSimulation();StartSimulation();}
        runtimeSmoke.BeforeTick(done);
        bool runtimeStepping=g_DebugPaused&&g_DebugStep;
        float runtimeDt=(g_PhysicsRunning&&g_DebugPaused)?(g_DebugStep?1.f/60:0.f):dt;g_DebugStep=false;
        if(runtimeDt>0){UpdateLuaScript(runtimeDt);if(g_PhysicsRunning)AdvanceAnimations(runtimeDt);}
        if(g_PhysicsRunning&&runtimeDt>0) {
            if((g_PlayerMode||g_Studio.SceneActive)&&!io.WantTextInput) {
                const Uint8* keys=SDL_GetKeyboardState(nullptr);
                for(auto& object:g_Objects)if(object.Character&&object.Dynamic) {
                    float x=float(keys[SDL_SCANCODE_D])-float(keys[SDL_SCANCODE_A]);
                    float z=float(keys[SDL_SCANCODE_S])-float(keys[SDL_SCANCODE_W]);
                    bool jump=keys[SDL_SCANCODE_SPACE]!=0;gameSmoke.Input(object,x,z,jump);
                    float length=std::sqrt(x*x+z*z);if(length>0){x/=length;z/=length;}
                    float angle=-cameraAngleY*PI/180,c=std::cos(angle),sn=std::sin(angle);
                    object.Velocity[0]=(x*c+z*sn)*object.MoveSpeed;object.Velocity[2]=(-x*sn+z*c)*object.MoveSpeed;
                    if(jump&&object.Grounded)object.Velocity[1]=object.JumpSpeed;
                }
            }
            AdvancePhysics(g_Objects,g_Physics,runtimeDt);
            UpdateGameplay();if(g_TriggerBudgetExceeded){g_SimulationRunning=false;g_DebugPaused=true;g_LastLuaError="Trigger/actor pair budget exceeded; simulation paused before dropping events";AppendConsole(g_LastLuaError+"\n");}UpdateManagedScripts(runtimeDt);DispatchGameEvents(runtimeStepping);
        }

        UpdateStudioFont(window);
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        gizmoSmoke.Input(cameraDistance,cameraAngleX,cameraAngleY,cameraTarget);
        selectionSmoke.Input(cameraDistance,cameraAngleX,cameraAngleY,cameraTarget);
        guiSmoke.Input();
        ImGui::NewFrame();
        ImGuizmo::BeginFrame();

        gameSmoke.Audio();
        if(!g_PlayerMode){if(g_PhysicsRunning&&!cameraWasPlaying){editCameraDistance=cameraDistance;editCameraPitch=cameraAngleX;editCameraYaw=cameraAngleY;std::copy(cameraTarget,cameraTarget+3,editCameraTarget);}if(!g_PhysicsRunning&&cameraWasPlaying){cameraDistance=editCameraDistance;cameraAngleX=editCameraPitch;cameraAngleY=editCameraYaw;std::copy(editCameraTarget,editCameraTarget+3,cameraTarget);}cameraWasPlaying=g_PhysicsRunning;}
        FollowGameCamera(cameraDistance,cameraAngleX,cameraAngleY,cameraTarget);
        if(!g_PlayerMode){
        // Transparent DockSpace Setup (PassthruCentralNode + NoBackground so 3D scene is visible)
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);
        ImGui::SetNextWindowViewport(viewport->ID);
        ImGuiWindowFlags window_flags_dock = ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoDocking;
        window_flags_dock |= ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove;
        window_flags_dock |= ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoBackground;

        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::Begin("DockSpace", nullptr, window_flags_dock);
        ImGui::PopStyleVar(3);

        ImGuiID dockspace_id = ImGui::GetID("MyDockSpace");
        BuildStudioLayout(dockspace_id,viewport);
        ImGui::DockSpace(dockspace_id, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_PassthruCentralNode);

        if (ImGui::BeginMenuBar()) {
            if (ImGui::BeginMenu("File")) {
                ImGui::InputText("Project path",g_ProjectPath,sizeof(g_ProjectPath));
                if(ImGui::MenuItem("Import static GLB..."))ImGui::OpenPopup("Import GLB");
                if(ImGui::BeginPopup("Import GLB")){static char modelPath[512]="model.glb";ImGui::InputText("GLB path",modelPath,sizeof(modelPath));if(ImGui::Button("Import")){ImportStudioGLB(modelPath);ImGui::CloseCurrentPopup();}ImGui::EndPopup();}
                if(ImGui::MenuItem("Save Project","Ctrl+S",false,!g_PhysicsRunning))SaveCurrentProject();
                if(ImGui::MenuItem("Save Project As...",nullptr,false,!g_PhysicsRunning))g_OpenSaveAs=true;
                if(ImGui::MenuItem("Load Project"))RequestProjectAction(2,g_ProjectPath);
                if(ImGui::MenuItem("Export GLB"))BeginExportGLB(g_ProjectDirectory.empty()?"export.glb":ConfinedAssetPath("export.glb",g_ProjectDirectory));
                if (ImGui::MenuItem("Clear Scene")) {
                    RequestProjectAction(3);
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Exit")) RequestProjectAction(1);
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("View")) {
                ImGui::MenuItem("Show Grid", nullptr, &g_ShowGrid);
                ImGui::MenuItem("Show World Axes", nullptr, &g_ShowAxes);
                ImGui::MenuItem("Global Wireframe", nullptr, &g_GlobalWireframe);
                ImGui::EndMenu();
            }
            StudioMenu();
            ImGui::Separator();
            if (ImGui::Button(g_SimulationRunning ? "Pause Lua (on_update)" : "Play Lua (on_update)")) {
                g_SimulationRunning = !g_SimulationRunning;
            }
            ImGui::Text(" | Objects: %d | FPS: %.1f", (int)g_Objects.size(), io.Framerate);
            if(shownDirty)ImGui::TextUnformatted(" * Unsaved");
            ImGui::EndMenuBar();
        }
        ImGui::End();

        PollExportGLB();bool wasModelBusy=g_ModelBusy;PollModelJob();if(wasModelBusy&&!g_ModelBusy)historyPending=true;
        RenderProjectDialogs();if(g_ExitRequested)done=true;
        if(!g_ShowProjectPicker)RenderStudio(cameraDistance,cameraAngleX,cameraAngleY,cameraTarget,dt);
        RenderProjectLauncher();
        gizmoSmoke.Check();if(gizmoSmoke.Done)done=true;
        selectionSmoke.Check();if(selectionSmoke.Done)done=true;
        RenderStudioAudio();

        if(historyPending&&!g_PhysicsRunning&&!g_AnimationPreview&&!ImGui::IsAnyItemActive()&&!ImGuizmo::IsUsing()&&!ImGui::IsMouseDown(ImGuiMouseButton_Left)){g_ObjectHistory.Capture(g_Objects);shownDirty=ProjectDirty();historyPending=false;}


        }else{g_Studio.SceneActive=true;g_Studio.SceneMin=ImVec2(0,0);g_Studio.SceneSize=io.DisplaySize;}
        DrawGameHUD();guiSmoke.Check(done);
        Vec3 listener=CameraVector({0,0,cameraDistance},cameraAngleX,cameraAngleY);float listenerPosition[3]={listener.x+cameraTarget[0],listener.y+cameraTarget[1],listener.z+cameraTarget[2]};studio_audio_listener(listenerPosition,g_Preferences.MasterVolume);
        // Rendering
        ImGui::Render();

        int fb_width = (int)(io.DisplaySize.x * io.DisplayFramebufferScale.x);
        int fb_height = (int)(io.DisplaySize.y * io.DisplayFramebufferScale.y);
        if (fb_width <= 0 || fb_height <= 0) {
            if(!g_PlayerMode&&!g_ShowProjectPicker&&(g_RequestRecovery||SDL_GetTicks()-lastRecovery>=Uint32(g_Preferences.RecoverySeconds*1000))){lastRecovery=SDL_GetTicks();g_RequestRecovery=false;if(ProjectDirty())SaveRecoverySnapshot();}
        SDL_GL_SwapWindow(window);
            continue;
        }

        glViewport(0, 0, fb_width, fb_height);
        glClearColor(0.035f, 0.045f, 0.065f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);

        if(g_Studio.SceneActive) {
        float pixelScaleX=io.DisplayFramebufferScale.x,pixelScaleY=io.DisplayFramebufferScale.y;
        int sceneWidth=std::max(1,int(g_Studio.SceneSize.x*pixelScaleX)),sceneHeight=std::max(1,int(g_Studio.SceneSize.y*pixelScaleY));
        const int displaySceneWidth=sceneWidth,displaySceneHeight=sceneHeight;
        sceneWidth=std::max(1,int(sceneWidth*g_Preferences.RenderScale));
        sceneHeight=std::max(1,int(sceneHeight*g_Preferences.RenderScale));
        g_ViewportTarget.ConfigurePostProcess(g_Preferences.RenderQuality,g_Preferences.Exposure,g_PlayerMode&&g_Preferences.RenderScale<1.f,g_Preferences.ViewportShading>=2);
        if(!g_PlayerMode||g_ViewportTarget.PostProcessEnabled()||g_Preferences.RenderScale<1.f)g_ViewportTarget.Resize(sceneWidth,sceneHeight);
        g_ViewportTarget.BindFramebuffer(GL_FRAMEBUFFER,g_ViewportTarget.SceneFramebuffer(g_PlayerMode));
        glViewport(0,0,sceneWidth,sceneHeight);glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
        RenderSky();
        // Setup 3D Projection Matrix
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        float aspect = float(sceneWidth) / float(sceneHeight);
        float fov = g_Preferences.Fov * PI / 180.0f;
        float zNear = 0.1f;
        float zFar = g_Preferences.FarClip;
        float f = 1.0f / std::tan(fov / 2.0f);
        float proj[16] = {
            f / aspect, 0, 0, 0,
            0, f, 0, 0,
            0, 0, (zFar + zNear) / (zNear - zFar), -1,
            0, 0, (2 * zFar * zNear) / (zNear - zFar), 0
        };
        glLoadMatrixf(proj);

        // Setup View Matrix (Camera Orbit + Pan Target)
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        glTranslatef(0.0f, 0.0f, -cameraDistance);
        glRotatef(cameraAngleX, 1.0f, 0.0f, 0.0f);
        glRotatef(cameraAngleY, 0.0f, 1.0f, 0.0f);
        glTranslatef(-cameraTarget[0], -cameraTarget[1], -cameraTarget[2]);

        if (g_ShowGrid&&!g_PlayerMode&&!g_PhysicsRunning) {
            RenderGrid(cameraDistance,cameraTarget);
        }
        if (g_ShowAxes&&!g_PlayerMode&&!g_PhysicsRunning) {
            RenderAxesGizmo(1.5f);
        }

        // Render GameObjects. Cache lifetime spans the complete scene frame.
        g_StudioMeshCaching=g_Preferences.CachedRenderer;
        BeginStudioRenderFrame();
        bool shadowReady=false;
        if(g_Preferences.ViewportShading==3&&g_Preferences.RenderQuality==2&&g_Preferences.CachedRenderer){
          shadowReady=g_SceneShadows.BeginDepth(cameraTarget,25.f);
          if(shadowReady){
            for(const auto& object:g_Objects)if(object.Visible){
              glPushMatrix();glTranslatef(object.Position[0],object.Position[1],object.Position[2]);
              glRotatef(object.Rotation[0],1,0,0);glRotatef(object.Rotation[1],0,1,0);glRotatef(object.Rotation[2],0,0,1);
              glScalef(object.Scale[0],object.Scale[1],object.Scale[2]);RenderLitMesh(object, true);glPopMatrix();
            }
            g_SceneShadows.EndDepth();
          }
        }else if(g_Preferences.ViewportShading<2)g_SceneShadows.Disable();
        float cameraView[16];glGetFloatv(GL_MODELVIEW_MATRIX,cameraView);
        bool lightingReady=g_Preferences.ViewportShading>=2&&g_SceneShadows.BeginLighting(cameraView,g_ViewportTarget.HdrActive,shadowReady);
        g_StudioTexturesEnabled=g_Preferences.ViewportShading>=2;
        float viewProjection[16]={};
        for(int column=0;column<4;++column)for(int row=0;row<4;++row)for(int k=0;k<4;++k)
          viewProjection[column*4+row]+=proj[k*4+row]*cameraView[column*4+k];
        SetStudioRenderFrustum(viewProjection);
        for (int i = 0; i < (int)g_Objects.size(); ++i) {
            const GameObject& obj = g_Objects[i];
            if (!obj.Visible) continue;

            glPushMatrix();
            glTranslatef(obj.Position[0], obj.Position[1], obj.Position[2]);
            glRotatef(obj.Rotation[0], 1.0f, 0.0f, 0.0f);
            glRotatef(obj.Rotation[1], 0.0f, 1.0f, 0.0f);
            glRotatef(obj.Rotation[2], 0.0f, 0.0f, 1.0f);
            glScalef(obj.Scale[0], obj.Scale[1], obj.Scale[2]);

            bool useWireframe = g_Preferences.ViewportShading==0||g_GlobalWireframe || obj.Wireframe;
            if (useWireframe) {
                glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
            }

            if(g_Preferences.CachedRenderer)RenderLitMesh(obj);
            else if(lightingReady||!obj.Materials.empty()||!obj.Normals.empty())RenderLitMeshLegacy(obj);
            else if(!obj.Vertices.empty())RenderEditableMesh(obj);
            else switch (obj.Type) {
                case MeshType::Cube:     RenderCube(obj.Color);     break;
                case MeshType::Pyramid:  RenderPyramid(obj.Color);  break;
                case MeshType::Sphere:   RenderSphere(obj.Color);   break;
                case MeshType::Cylinder: RenderCylinder(obj.Color); break;
                case MeshType::Plane:    RenderPlane(obj.Color);    break;
            }

            if (useWireframe) {
                glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
            }

            if (!g_PlayerMode&&(obj.Selected || i == g_SelectedObjectIndex)) {
                if(lightingReady)g_SceneShadows.EndLighting();
                if(obj.Vertices.empty())RenderSelectionBox();
                else {
                    float lo[3]={obj.Vertices[0],obj.Vertices[1],obj.Vertices[2]},hi[3]={lo[0],lo[1],lo[2]};
                    for(size_t vertex=0;vertex<obj.Vertices.size();vertex+=3)for(int k=0;k<3;++k){lo[k]=std::min(lo[k],obj.Vertices[vertex+k]);hi[k]=std::max(hi[k],obj.Vertices[vertex+k]);}
                    glPushMatrix();glTranslatef((lo[0]+hi[0])*.5f,(lo[1]+hi[1])*.5f,(lo[2]+hi[2])*.5f);glScalef(hi[0]-lo[0],hi[1]-lo[1],hi[2]-lo[2]);RenderSelectionBox();glPopMatrix();
                }
                RenderAxesGizmo(0.8f);
                if(lightingReady)g_SceneShadows.BeginLighting(cameraView,g_ViewportTarget.HdrActive,shadowReady);
            }

            glPopMatrix();
        }

        g_SceneShadows.EndLighting();
        RenderDebugBounds();
        EndStudioRenderFrame();
        if(g_Studio.BrushHit){glDisable(GL_DEPTH_TEST);glPointSize(10);glColor3f(1,.75f,.25f);glBegin(GL_POINTS);glVertex3f(g_Studio.BrushWorld.x,g_Studio.BrushWorld.y,g_Studio.BrushWorld.z);glEnd();glPointSize(1);glEnable(GL_DEPTH_TEST);}
        g_ViewportTarget.FinishScene(g_PlayerMode,displaySceneWidth,displaySceneHeight);
        }
        g_ViewportTarget.BindFramebuffer(GL_FRAMEBUFFER,0);
        glViewport(0,0,fb_width,fb_height);
        // Render ImGui overlay
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        bool captureNow=gameSmoke.Enabled?(g_GameScore==3&&!gameSmoke.Captured):(++captureFrame==5);
        if(capturePath&&captureNow&&fb_width<=4096&&fb_height<=4096) {
            gameSmoke.Captured=true;
            std::vector<unsigned char> pixels(size_t(fb_width)*fb_height*3);
            glPixelStorei(GL_PACK_ALIGNMENT,1);glReadPixels(0,0,fb_width,fb_height,GL_RGB,GL_UNSIGNED_BYTE,pixels.data());
            stbi_flip_vertically_on_write(1);auto write=[](void* context,void* bytes,int n){FILE* out=static_cast<FILE*>(context);std::fwrite(bytes,1,size_t(n),out);};FILE* out=AssetOpen(capturePath,"wb");if(out){stbi_write_png_to_func(write,out,fb_width,fb_height,3,pixels.data(),fb_width*3);std::fclose(out);}stbi_flip_vertically_on_write(0);
        }
        if(!g_PlayerMode&&!g_ShowProjectPicker&&(g_RequestRecovery||SDL_GetTicks()-lastRecovery>=Uint32(g_Preferences.RecoverySeconds*1000))){lastRecovery=SDL_GetTicks();g_RequestRecovery=false;if(ProjectDirty())SaveRecoverySnapshot();}
        SDL_GL_SwapWindow(window);
        if(gameSmoke.Enabled){if(gameSmoke.Phase==0&&g_GameScore==3&&gameSmoke.AudioEnergy>.01){g_RestartGame=true;gameSmoke.Phase=1;}else if(gameSmoke.Phase==1&&g_GameScore==0){bool reset=true;for(const auto& o:g_Objects)if(o.Name.find("Gem ")==0){auto p=o.Properties.find("Collected");reset=reset&&p!=o.Properties.end()&&!p->second.BoolValue;}if(reset){gameSmoke.Passed=true;done=true;}}}
    }
    if(gameSmoke.Enabled)std::cout<<(gameSmoke.Passed?"PASS: third-person input, physics, all pickups, score, embedded audio, HUD and restart\n":"FAIL: third-person game smoke did not complete\n");

    if(gameSmoke.Enabled&&!gameSmoke.Passed){std::cerr<<"score="<<g_GameScore<<" audio="<<gameSmoke.AudioEnergy<<"\n";for(const auto& o:g_Objects)if(o.Character)std::cerr<<"player="<<o.Position[0]<<","<<o.Position[1]<<","<<o.Position[2]<<" velocity="<<o.Velocity[0]<<","<<o.Velocity[1]<<","<<o.Velocity[2]<<" dynamic="<<o.Dynamic<<"\n";std::cerr<<"frames="<<gameSmoke.Frames<<" elapsed="<<(SDL_GetTicks()-start_time)<<" physics="<<g_PhysicsRunning<<" dtacc="<<g_Physics.Accumulator<<"\n";std::cerr<<"phase="<<gameSmoke.Phase<<"\n";for(const auto& o:g_Objects)if(o.Name.find("Gem ")==0)std::cerr<<o.Name<<" collected="<<o.Properties.at("Collected").BoolValue<<" position="<<o.Position[0]<<","<<o.Position[1]<<","<<o.Position[2]<<"\n";std::cerr<<g_ConsoleOutput;}
    SDL_SetRelativeMouseMode(SDL_FALSE);
    // Cleanup
    FinishBackgroundAssetJobs();
    if(!g_PlayerMode)PersistStudioPreferences();
    StopManagedScripts();
    ShutdownLuaState();
    studio_audio_shutdown();
    ClearStudioTextures();
    g_SceneShadows.Destroy();
    if(g_LogoTexture)glDeleteTextures(1,&g_LogoTexture);
    g_ViewportTarget.Destroy();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();

    SDL_GL_DeleteContext(gl_context);
    SDL_DestroyWindow(window);
    SDL_Quit();

    return (guiSmoke.Enabled&&!guiSmoke.Passed)||(selectionSmoke.Enabled&&!selectionSmoke.Passed)||(runtimeSmoke.Enabled&&!runtimeSmoke.Passed)||(gizmoSmoke.Enabled&&!gizmoSmoke.Passed)||(gameSmoke.Enabled&&!gameSmoke.Passed)?1:0;
}
