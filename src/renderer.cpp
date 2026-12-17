#include "ashfall/renderer.hpp"
#include <GL/glew.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace ashfall {
namespace {
GLuint shader(GLenum type, const char* source) {
    const GLuint id = glCreateShader(type);
    glShaderSource(id, 1, &source, nullptr);
    glCompileShader(id);
    GLint ok = 0;
    glGetShaderiv(id, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        std::array<char, 4096> log{};
        glGetShaderInfoLog(id, static_cast<GLsizei>(log.size()), nullptr, log.data());
        glDeleteShader(id);
        throw std::runtime_error(std::string("Shader compilation: ") + log.data());
    }
    return id;
}
GLuint program(const char* vs, const char* fs) {
    GLuint vertex = shader(GL_VERTEX_SHADER, vs), fragment = 0;
    try { fragment = shader(GL_FRAGMENT_SHADER, fs); }
    catch (...) { glDeleteShader(vertex); throw; }
    const GLuint id = glCreateProgram();
    glAttachShader(id, vertex); glAttachShader(id, fragment);
    glBindAttribLocation(id, 0, "aPosition");
    glBindAttribLocation(id, 1, "aDetail");
    glBindAttribLocation(id, 2, "aBones");
    glBindAttribLocation(id, 3, "aWeights");
    glLinkProgram(id);
    glDeleteShader(vertex); glDeleteShader(fragment);
    GLint ok = 0;
    glGetProgramiv(id, GL_LINK_STATUS, &ok);
    if (!ok) {
        std::array<char, 4096> log{};
        glGetProgramInfoLog(id, static_cast<GLsizei>(log.size()), nullptr, log.data());
        glDeleteProgram(id);
        throw std::runtime_error(std::string("Shader link: ") + log.data());
    }
    return id;
}

// Shared by the sky and terrain fog, so distant terrain dissolves into the sky behind it.
#define ASHFALL_SKY_GRADIENT R"GLSL(
uniform vec3 uHorizon;
uniform vec3 uZenith;
vec3 skyGradient(vec3 direction) {
    float up = clamp(direction.y, 0.0, 1.0);
    return mix(uHorizon, uZenith, 1.0 - pow(1.0 - up, 3.5));
}
)GLSL"
// Lamps are evaluated per vertex: vertices are about a unit apart, far smaller than a lamp.
#define ASHFALL_VERTEX_COMMON R"GLSL(
uniform mat4 uViewProjection;
uniform vec3 uEye;
uniform vec2 uSnap;
uniform vec4 uLamps[4]; // position and radius; zero radius is unused
vec3 lampLight(vec3 p) {
    float near = max(0.0, 1.0 - length(p - uEye) / 11.0);
    vec3 light = vec3(0.78, 0.70, 0.62) * near * near; // the player's own work light
    for (int i = 0; i < 4; ++i) {
        float reach = max(0.0, 1.0 - length(p - uLamps[i].xyz) / max(uLamps[i].w, 0.001));
        light += vec3(0.45, 1.05, 1.10) * reach * reach;
    }
    return light;
}
// Snapping to a coarse screen grid gives the unstable PS1 look. Shared vertices snap
// alike, so closed surfaces stay closed.
vec4 project(vec3 p) {
    vec4 clip = uViewProjection * vec4(p, 1.0);
    if (clip.w > 0.2) clip.xy = floor(clip.xy / clip.w * uSnap + 0.5) / uSnap * clip.w;
    return clip;
}
)GLSL"
#define ASHFALL_FRAGMENT_COMMON ASHFALL_SKY_GRADIENT R"GLSL(
uniform float uDaylight;
uniform vec2 uFogRange;
uniform vec3 uKey; // direction toward the main light
vec3 shadeSurface(vec3 albedo, vec3 normal, float exposure, vec3 lamp) {
    // A hard split between a warm key light and cold shadow, not an even grey falloff.
    float key = smoothstep(-0.10, 1.08, dot(normal, uKey));
    vec3 sky = mix(vec3(0.36, 0.28, 0.36), vec3(1.16, 1.02, 0.90), key) * uDaylight * max(exposure, 0.05);
    return albedo * (sky + lamp * (1.0 - min(1.0, 1.25 * exposure * uDaylight)));
}
vec3 applyFog(vec3 color, vec3 relative, float exposure) {
    float distance = length(relative);
    float fog = smoothstep(uFogRange.x, uFogRange.y, distance);
    return mix(color, skyGradient(relative / max(distance, 0.001)) * max(exposure, 0.15), fog);
}
)GLSL"
constexpr const char* WorldVertex = "#version 140\n" ASHFALL_VERTEX_COMMON R"GLSL(
in vec3 aPosition;
in vec4 aDetail; // material, exposure
uniform vec3 uOffset;
flat out float vLayer;
out float vExposure;
out vec3 vPosition;
out vec3 vRelative;
out vec3 vLamp;
void main() {
    vec3 p = aPosition / 256.0 - vec3(1.0, 0.0, 1.0) + uOffset;
    vLayer = aDetail.x;
    vExposure = aDetail.y / 255.0;
    vPosition = p;
    vRelative = p - uEye;
    vLamp = lampLight(p);
    gl_Position = project(p);
}
)GLSL";
constexpr const char* WorldFragment = "#version 140\n" ASHFALL_FRAGMENT_COMMON R"GLSL(
uniform sampler2DArray uTiles;
flat in float vLayer;
in float vExposure;
in vec3 vPosition;
in vec3 vRelative;
in vec3 vLamp;
out vec4 color;
void main() {
    // Facets come from screen derivatives, so vertices can be shared between triangles.
    vec3 normal = normalize(cross(dFdx(vRelative), dFdy(vRelative)));
    vec3 side = abs(normal);
    vec2 uv = side.y > 0.6 ? vPosition.xz : (side.x > side.z ? vPosition.zy : vPosition.xy);
    vec3 albedo = texture(uTiles, vec3(uv * 0.5, vLayer)).rgb;
    float glow = 0.0;
    if (vLayer > 3.5 && vLayer < 4.5) { // rock shows sediment bands
        float band = fract(sin(floor(vPosition.y * 0.45 + 0.15 * sin(vPosition.x * 0.3)) * 12.9898) * 43758.5);
        albedo *= mix(vec3(0.72, 0.70, 0.84), vec3(1.30, 1.10, 1.02), band);
    } else if (vLayer > 5.5 && vLayer < 6.5) {
        glow = 0.55;
    } else if (vLayer > 8.5 && vLayer < 10.5) { // brick and masonry courses
        vec2 course = uv * (vLayer < 9.5 ? vec2(1.25, 2.5) : vec2(0.75, 1.5));
        course.x += 0.5 * mod(floor(course.y), 2.0);
        vec2 edge = fract(course);
        float tone = fract(sin(dot(floor(course), vec2(12.99, 78.23))) * 43758.5);
        albedo *= edge.x < 0.09 || edge.y < 0.16 ? 0.58 : 0.82 + 0.36 * tone;
    } else if (vLayer > 7.5 && vLayer < 8.5) { // poured concrete, streaked by weather
        float streak = fract(sin(floor((vPosition.x + vPosition.z) * 1.5) * 91.7) * 437.5);
        albedo *= fract(uv.y * 0.25) < 0.035 ? 0.62 : 0.86 + 0.2 * streak;
    } else if (vLayer > 10.5 && vLayer < 11.5) { // paving slabs
        vec2 slab = fract(uv * 0.5);
        albedo *= min(slab.x, slab.y) < 0.06 ? 0.6 : 1.0;
    } else if (vLayer > 11.5 && vLayer < 12.5) { // embers still smoulder in the burnt ground
        float ember = fract(sin(dot(floor(uv * 9.0), vec2(27.17, 61.73))) * 24634.6);
        if (ember > 0.995) { albedo = vec3(1.0, 0.32, 0.08); glow = 0.9; }
    }
    vec3 lit = shadeSurface(albedo, normal, vExposure, vLamp) + albedo * glow;
    color = vec4(applyFog(lit, vRelative, vExposure), 1.0);
}
)GLSL";
// One oversized triangle generated from gl_VertexID; needs no vertex buffer.
constexpr const char* ScreenVertex = R"GLSL(#version 140
out vec2 vScreen;
void main() {
    vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);
    vScreen = p;
    gl_Position = vec4(p, 1.0, 1.0); // far plane: only fills pixels terrain left empty
}
)GLSL";
constexpr const char* SkyFragment = "#version 140\n" ASHFALL_SKY_GRADIENT R"GLSL(
uniform mat4 uInverseView;
uniform vec3 uSun;
in vec2 vScreen;
out vec4 color;
float hash(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
float noise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(i), hash(i + vec2(1, 0)), f.x),
               mix(hash(i + vec2(0, 1)), hash(i + vec2(1, 1)), f.x), f.y);
}
void main() {
    vec4 world = uInverseView * vec4(vScreen, 1.0, 1.0);
    vec3 direction = normalize(world.xyz / world.w);
    vec3 sky = skyGradient(direction);
    float facing = max(dot(direction, uSun), 0.0);
    sky += uHorizon * (0.55 * pow(facing, 24.0));
    sky = mix(sky, vec3(1.0, 0.93, 0.74), step(0.9962, facing));
    if (direction.y > 0.02) {
        // Smoke is a flat layer overhead, thresholded into hard-edged slabs.
        vec2 p = direction.xz / (direction.y + 0.12) * 1.7 + 40.0;
        float smoke = noise(p) * 0.65 + noise(p * 2.7) * 0.35;
        float cover = smoothstep(0.50, 0.58, smoke) * 0.55 + smoothstep(0.62, 0.68, smoke) * 0.25;
        sky = mix(sky, uZenith * 0.55, cover * smoothstep(0.04, 0.30, direction.y));
    }
    color = vec4(sky, 1.0);
}
)GLSL";
// Upscales the scene to the window with hard pixels, grades it, then reduces it
// to a few levels per channel. Dithering follows scene pixels, not window pixels.
constexpr const char* PostFragment = R"GLSL(#version 140
uniform sampler2D uScene;
uniform float uLevels; // zero disables colour reduction
uniform bool uDither;
in vec2 vScreen;
out vec4 color;
const float Bayer[16] = float[16](0.0, 8.0, 2.0, 10.0, 12.0, 4.0, 14.0, 6.0,
                                  3.0, 11.0, 1.0, 9.0, 15.0, 7.0, 13.0, 5.0);
void main() {
    ivec2 size = textureSize(uScene, 0);
    vec2 uv = vScreen * 0.5 + 0.5;
    ivec2 pixel = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
    vec3 c = texelFetch(uScene, pixel, 0).rgb;
    c = mix(vec3(dot(c, vec3(0.299, 0.587, 0.114))), c, 1.12);
    c = clamp(c, 0.0, 1.0);
    c = mix(c, c * c * (3.0 - 2.0 * c), 0.45);
    c *= 1.0 - 0.16 * dot(vScreen, vScreen) * 0.5;
    if (uLevels > 1.0) {
        float threshold = uDither ? (Bayer[(pixel.y & 3) * 4 + (pixel.x & 3)] + 0.5) / 16.0 : 0.5;
        c = floor(c * (uLevels - 1.0) + threshold) / (uLevels - 1.0);
    }
    color = vec4(c, 1.0);
}
)GLSL";
// Creatures, scenery, and debris: one flat color per face.
constexpr const char* ModelVertexShader = "#version 140\n" ASHFALL_VERTEX_COMMON R"GLSL(
in vec3 aPosition;
in vec4 aDetail; // color, then daylight exposure; negative marks a glowing surface
uniform vec3 uOffset;
flat out vec3 vColor;
flat out float vExposure;
out vec3 vRelative;
out vec3 vLamp;
void main() {
    vec3 p = aPosition + uOffset;
    vColor = aDetail.rgb;
    vExposure = aDetail.a;
    vRelative = p - uEye;
    vLamp = lampLight(p);
    gl_Position = project(p);
}
)GLSL";
constexpr const char* ModelFragment = "#version 140\n" ASHFALL_FRAGMENT_COMMON R"GLSL(
flat in vec3 vColor;
flat in float vExposure;
in vec3 vRelative;
in vec3 vLamp;
out vec4 color;
void main() {
    vec3 normal = normalize(cross(dFdx(vRelative), dFdy(vRelative)));
    vec3 lit = vExposure < 0.0 ? vColor : shadeSurface(vColor, normal, vExposure, vLamp);
    color = vec4(applyFog(lit, vRelative, abs(vExposure)), 1.0);
}
)GLSL";
// Textured, skinned characters. Bones already include the player's position.
constexpr const char* CharacterVertexShader = "#version 140\n" ASHFALL_VERTEX_COMMON R"GLSL(
in vec3 aPosition;
in vec3 aDetail; // u, v, layer
in vec4 aBones;
in vec4 aWeights;
uniform mat4 uBones[20];
out vec3 vTexture;
out vec3 vRelative;
out vec3 vLamp;
void main() {
    mat4 skin = uBones[int(aBones.x)] * aWeights.x + uBones[int(aBones.y)] * aWeights.y +
                uBones[int(aBones.z)] * aWeights.z + uBones[int(aBones.w)] * aWeights.w;
    vec3 p = (skin * vec4(aPosition, 1.0)).xyz;
    vTexture = aDetail;
    vRelative = p - uEye;
    vLamp = lampLight(p);
    gl_Position = project(p);
}
)GLSL";
static_assert(BoneCount == 20, "uBones in CharacterVertexShader must match");
constexpr const char* CharacterFragment = "#version 140\n" ASHFALL_FRAGMENT_COMMON R"GLSL(
uniform sampler2DArray uSkin;
uniform float uExposure;
in vec3 vTexture;
in vec3 vRelative;
in vec3 vLamp;
out vec4 color;
void main() {
    vec4 skin = texture(uSkin, vTexture);
    if (skin.a < 0.5) discard; // hair and lace have hard cut-out edges
    vec3 normal = normalize(cross(dFdx(vRelative), dFdy(vRelative)));
    normal = normalize(normal + uKey * 0.8); // painted faces stay readable in shadow
    color = vec4(applyFog(shadeSurface(skin.rgb, normal, uExposure, vLamp), vRelative, uExposure), 1.0);
}
)GLSL";
constexpr const char* UiVertex = R"GLSL(#version 140
in vec2 aPosition;
in vec4 aDetail;
uniform vec2 uSize;
out vec4 vColor;
void main() {
    gl_Position = vec4(aPosition.x/uSize.x*2.0-1.0, 1.0-aPosition.y/uSize.y*2.0, 0.0, 1.0);
    vColor = aDetail;
}
)GLSL";
constexpr const char* UiFragment = R"GLSL(#version 140
in vec4 vColor;
out vec4 color;
void main() { color = vColor; }
)GLSL";
constexpr const char* LineVertex = R"GLSL(#version 140
in vec3 aPosition;
uniform mat4 uViewProjection;
void main() { gl_Position = uViewProjection * vec4(aPosition, 1.0); }
)GLSL";
constexpr const char* LineFragment = R"GLSL(#version 140
out vec4 color;
void main() { color = vec4(1.0, 0.16, 0.10, 1.0); }
)GLSL";

struct ModelVertex { glm::vec3 position; glm::vec3 color; float exposure; };
struct FarVertex { glm::vec3 position; std::array<std::uint8_t, 4> detail; }; // same units as Vertex
void terrainLayout() {
    glEnableVertexAttribArray(0); glEnableVertexAttribArray(1);
    glVertexAttribPointer(0, 3, GL_UNSIGNED_SHORT, GL_FALSE, sizeof(Vertex), nullptr);
    glVertexAttribPointer(1, 2, GL_UNSIGNED_BYTE, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(6));
}
void modelLayout() {
    glEnableVertexAttribArray(0); glEnableVertexAttribArray(1);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(ModelVertex), nullptr);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(ModelVertex), reinterpret_cast<void*>(3 * sizeof(float)));
}
template <typename T> void fill(GLenum target, const std::vector<T>& data, GLenum usage) {
    glBufferData(target, static_cast<GLsizeiptr>(data.size() * sizeof(T)), data.data(), usage);
}
struct GpuMesh {
    GLuint vao{}, vbo{}, ebo{}, propVao{}, propVbo{};
    GLsizei count{}, propCount{};
    std::size_t bytes{};
    GpuMesh() = default;
    GpuMesh(const GpuMesh&) = delete;
    GpuMesh& operator=(const GpuMesh&) = delete;
    ~GpuMesh() {
        glDeleteBuffers(1, &vbo); glDeleteBuffers(1, &ebo); glDeleteVertexArrays(1, &vao);
        glDeleteBuffers(1, &propVbo); glDeleteVertexArrays(1, &propVao);
    }
    void upload(const Mesh& mesh, const std::vector<ModelVertex>& props) {
        if (mesh.indices.size() > static_cast<std::size_t>(std::numeric_limits<GLsizei>::max()))
            throw std::runtime_error("Chunk mesh exceeds draw limit");
        if (!vao) {
            glGenVertexArrays(1, &vao); glGenBuffers(1, &vbo); glGenBuffers(1, &ebo);
            glGenVertexArrays(1, &propVao); glGenBuffers(1, &propVbo);
        }
        count = static_cast<GLsizei>(mesh.indices.size());
        propCount = static_cast<GLsizei>(props.size());
        bytes = mesh.vertices.size() * sizeof(Vertex) + mesh.indices.size() * sizeof(std::uint32_t) + props.size() * sizeof(ModelVertex);
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, vbo); fill(GL_ARRAY_BUFFER, mesh.vertices, GL_DYNAMIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo); fill(GL_ELEMENT_ARRAY_BUFFER, mesh.indices, GL_DYNAMIC_DRAW);
        terrainLayout();
        glBindVertexArray(propVao);
        glBindBuffer(GL_ARRAY_BUFFER, propVbo); fill(GL_ARRAY_BUFFER, props, GL_STATIC_DRAW);
        modelLayout();
        glBindVertexArray(0);
    }
};

// Original 5x7 bitmap alphabet; UI is one batched geometry draw, no font library.
using Glyph = std::array<std::uint8_t, 7>;
Glyph glyph(char c) {
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    switch (c) {
    case 'A': return {14,17,17,31,17,17,17}; case 'B': return {30,17,17,30,17,17,30};
    case 'C': return {14,17,16,16,16,17,14}; case 'D': return {30,17,17,17,17,17,30};
    case 'E': return {31,16,16,30,16,16,31}; case 'F': return {31,16,16,30,16,16,16};
    case 'G': return {14,17,16,23,17,17,15}; case 'H': return {17,17,17,31,17,17,17};
    case 'I': return {14,4,4,4,4,4,14}; case 'J': return {7,2,2,2,18,18,12};
    case 'K': return {17,18,20,24,20,18,17}; case 'L': return {16,16,16,16,16,16,31};
    case 'M': return {17,27,21,21,17,17,17}; case 'N': return {17,25,21,19,17,17,17};
    case 'O': return {14,17,17,17,17,17,14}; case 'P': return {30,17,17,30,16,16,16};
    case 'Q': return {14,17,17,17,21,18,13}; case 'R': return {30,17,17,30,20,18,17};
    case 'S': return {15,16,16,14,1,1,30}; case 'T': return {31,4,4,4,4,4,4};
    case 'U': return {17,17,17,17,17,17,14}; case 'V': return {17,17,17,17,17,10,4};
    case 'W': return {17,17,17,21,21,21,10}; case 'X': return {17,17,10,4,10,17,17};
    case 'Y': return {17,17,10,4,4,4,4}; case 'Z': return {31,1,2,4,8,16,31};
    case '0': return {14,17,19,21,25,17,14}; case '1': return {4,12,4,4,4,4,14};
    case '2': return {14,17,1,2,4,8,31}; case '3': return {30,1,1,14,1,1,30};
    case '4': return {2,6,10,18,31,2,2}; case '5': return {31,16,16,30,1,1,30};
    case '6': return {14,16,16,30,17,17,14}; case '7': return {31,1,2,4,8,8,8};
    case '8': return {14,17,17,14,17,17,14}; case '9': return {14,17,17,15,1,1,14};
    case ':': return {0,4,4,0,4,4,0}; case '.': return {0,0,0,0,0,4,4};
    case '-': return {0,0,0,31,0,0,0}; case '/': return {1,1,2,4,8,16,16};
    case '+': return {0,4,4,31,4,4,0}; case '>': return {16,8,4,2,4,8,16};
    case '[': return {14,8,8,8,8,8,14}; case ']': return {14,2,2,2,2,2,14};
    case '(': return {2,4,8,8,8,4,2}; case ')': return {8,4,2,2,2,4,8};
    case '!': return {4,4,4,4,4,0,4}; case '_': return {0,0,0,0,0,0,31};
    case '@': return {14,17,23,21,23,16,14};
    case '%': return {17,2,4,4,8,16,17}; case '=': return {0,0,31,0,31,0,0};
    default: return {};
    }
}
// Grimy 16x16 tiles: blotches at a coarse scale plus grain, crushed to a few tones so
// they stay readable after color reduction without hiding the facets.
std::vector<std::uint8_t> tilePixels() {
    constexpr int Size = 16, Cell = 4;
    std::vector<std::uint8_t> pixels(Size * Size * MaterialCount * 3);
    const auto random = [](int x, int y, std::size_t material) {
        auto h = static_cast<std::uint32_t>(x) * 0x9e3779b9U ^ static_cast<std::uint32_t>(y) * 0x85ebca6bU ^
                 static_cast<std::uint32_t>(material) * 0xc2b2ae35U;
        h ^= h >> 15U; h *= 0x2c1b3c6dU; h ^= h >> 12U; h *= 0x297a2d39U; h ^= h >> 15U;
        return static_cast<float>(h & 0xffffU) / 65535.0F;
    };
    for (std::size_t material = 0; material < MaterialCount; ++material) {
        // Lattice coordinates wrap, keeping repeated tiles seamless.
        const auto blotch = [&](int x, int y) {
            constexpr int Cells = Size / Cell;
            const int cx = x / Cell, cy = y / Cell;
            const float tx = static_cast<float>(x % Cell) / Cell, ty = static_cast<float>(y % Cell) / Cell;
            const auto at = [&](int i, int j) { return random(i % Cells + 100, j % Cells + 100, material); };
            return glm::mix(glm::mix(at(cx, cy), at(cx + 1, cy), tx), glm::mix(at(cx, cy + 1), at(cx + 1, cy + 1), tx), ty);
        };
        for (int y = 0; y < Size; ++y) for (int x = 0; x < Size; ++x) {
            const float grain = random(x, y, material);
            float light = 0.80F + std::floor((blotch(x, y) * 0.6F + grain * 0.4F) * 5.0F) * 0.085F;
            switch (static_cast<Material>(material)) {
            case Material::Moss: if (grain < 0.16F) light *= 0.62F; break;
            case Material::Soil: if (grain > 0.90F) light *= 1.35F; break; // pebbles
            case Material::Iron: light *= blotch(x, y) > 0.5F ? 1.15F : 0.50F; break;
            case Material::Crystal: light *= (x + y) % 7 == 0 ? 1.25F : 0.85F; break;
            default: break;
            }
            for (std::size_t c = 0; c < 3; ++c) {
                const auto index = ((material * Size + static_cast<std::size_t>(y)) * Size + static_cast<std::size_t>(x)) * 3 + c;
                pixels[index] = static_cast<std::uint8_t>(std::clamp(Materials[material].color[c] * light, 0.0F, 255.0F));
            }
        }
    }
    return pixels;
}
// Placeholder creatures are assembled from tapered boxes until authored models exist.
struct ModelBuilder {
    std::vector<ModelVertex>& out;
    float exposure = 1.0F;
    // `taper` scales the top face: 1 is a box, 0 is a spike.
    void box(const glm::mat4& transform, glm::vec3 lo, glm::vec3 hi, float taper, glm::vec3 color, bool glow = false) {
        const glm::vec3 middle = (lo + hi) * 0.5F;
        std::array<glm::vec3, 8> corners{};
        for (int i = 0; i < 8; ++i) {
            const float scale = i & 2 ? taper : 1.0F;
            const glm::vec3 p{middle.x + ((i & 1 ? hi.x : lo.x) - middle.x) * scale, i & 2 ? hi.y : lo.y,
                              middle.z + ((i & 4 ? hi.z : lo.z) - middle.z) * scale};
            corners[static_cast<std::size_t>(i)] = glm::vec3(transform * glm::vec4(p, 1.0F));
        }
        const glm::vec3 center = glm::vec3(transform * glm::vec4(middle, 1.0F));
        static constexpr std::array<std::array<std::size_t, 4>, 6> Faces = {{
            {0,2,6,4}, {1,5,7,3}, {0,4,5,1}, {2,3,7,6}, {0,1,3,2}, {4,6,7,5}}};
        for (const auto& face : Faces) {
            const glm::vec3 a = corners[face[0]], b = corners[face[1]], c = corners[face[2]], d = corners[face[3]];
            // Diagonals stay valid even when tapering collapses an edge.
            const glm::vec3 normal = glm::cross(c - a, d - b);
            if (glm::dot(normal, normal) < 1.0e-12F) continue;
            const bool outward = glm::dot(normal, (a + b + c + d) * 0.25F - center) >= 0.0F;
            const std::array<glm::vec3, 6> order = outward ? std::array<glm::vec3, 6>{a, b, c, a, c, d}
                                                           : std::array<glm::vec3, 6>{a, c, b, a, d, c};
            for (const auto& p : order) out.push_back({p, color, glow ? -1.0F : exposure});
        }
    }
    void prop(const Prop& p) {
        const glm::mat4 root = glm::scale(glm::rotate(glm::translate(glm::mat4(1.0F), p.position), p.yaw, glm::vec3(0, 1, 0)), glm::vec3(p.scale));
        const auto tilted = [&root](glm::vec3 at, float turn, float lean) {
            return glm::rotate(glm::rotate(glm::translate(root, at), turn, glm::vec3(0, 1, 0)), lean, glm::vec3(0, 0, 1));
        };
        switch (p.kind) {
        case PropKind::Tree: { // a bare trunk under stacked, skewed crowns
            const glm::vec3 bark{0.26F, 0.17F, 0.19F}, crown{0.66F, 0.12F, 0.12F};
            box(root, {-0.30F, -0.5F, -0.30F}, {0.30F, 3.6F, 0.30F}, 0.45F, bark);
            for (int i = 0; i < 3; ++i) {
                const float level = static_cast<float>(i), wide = 1.75F - level * 0.42F;
                const auto tier = tilted({0.0F, 2.1F + level * 1.15F, 0.0F}, level * 0.9F, 0.10F - level * 0.06F);
                box(tier, {-wide, 0.0F, -wide}, {wide, 1.55F, wide}, 0.18F, crown * (0.78F + level * 0.20F));
            }
            break;
        }
        case PropKind::Spire: { // dead, branching, and pale
            const glm::vec3 bone{0.64F, 0.58F, 0.56F};
            box(root, {-0.34F, -0.5F, -0.34F}, {0.34F, 5.2F, 0.34F}, 0.08F, bone);
            for (int i = 0; i < 3; ++i) {
                const float level = static_cast<float>(i);
                box(tilted({0.0F, 1.3F + level * 0.9F, 0.0F}, level * 2.2F, -0.95F), {-0.13F, 0.0F, -0.13F}, {0.13F, 1.9F - level * 0.4F, 0.13F}, 0.1F, bone * 0.86F);
            }
            break;
        }
        case PropKind::Rock:
            box(tilted({0, 0, 0}, 0.0F, 0.12F), {-0.62F, -0.5F, -0.48F}, {0.62F, 0.50F, 0.48F}, 0.55F, {0.42F, 0.37F, 0.46F});
            box(tilted({0.5F, 0, 0.35F}, 0.8F, -0.1F), {-0.30F, -0.4F, -0.30F}, {0.30F, 0.26F, 0.30F}, 0.5F, {0.36F, 0.32F, 0.41F});
            break;
        case PropKind::BurntTree: { // a charred, snapped trunk with a few stubs left
            const glm::vec3 char1{0.17F, 0.14F, 0.15F}, char2{0.25F, 0.20F, 0.20F};
            const auto trunk = tilted({0, -0.4F, 0}, 0.0F, 0.07F);
            box(trunk, {-0.26F, 0.0F, -0.26F}, {0.26F, 3.0F, 0.26F}, 0.62F, char1);
            box(glm::rotate(glm::translate(trunk, glm::vec3(0, 2.9F, 0)), 0.16F, glm::vec3(1, 0, 0)), {-0.16F, 0.0F, -0.16F}, {0.16F, 1.5F, 0.16F}, 0.06F, char2);
            for (int i = 0; i < 3; ++i) {
                const float level = static_cast<float>(i);
                box(tilted({0.0F, 1.5F + level * 0.55F, 0.0F}, level * 2.4F, -1.05F), {-0.08F, 0.0F, -0.08F}, {0.08F, 1.3F - level * 0.3F, 0.08F}, 0.15F, i == 1 ? char2 : char1);
            }
            break;
        }
        case PropKind::Stump:
            box(tilted({0, -0.3F, 0}, 0.0F, 0.05F), {-0.36F, 0.0F, -0.36F}, {0.36F, 0.85F, 0.36F}, 0.72F, {0.18F, 0.14F, 0.14F});
            box(tilted({0.12F, 0.45F, 0.05F}, 0.4F, 0.15F), {-0.12F, 0.0F, -0.10F}, {0.12F, 0.65F, 0.10F}, 0.05F, {0.34F, 0.24F, 0.20F});
            break;
        case PropKind::Wire: { // crossed stakes joined by strands
            const glm::vec3 stake{0.30F, 0.22F, 0.18F}, strand{0.42F, 0.34F, 0.32F};
            for (const float side : {-1.3F, 1.3F}) for (const float lean : {-0.7F, 0.7F})
                box(tilted({side, -0.1F, lean * -0.55F}, 1.5708F, lean), {-0.045F, 0.0F, -0.045F}, {0.045F, 1.35F, 0.045F}, 0.8F, stake);
            for (int i = 0; i < 5; ++i) {
                const float level = static_cast<float>(i);
                const auto line = glm::rotate(tilted({0, 0.25F + level * 0.17F, std::sin(level * 2.1F) * 0.25F}, 0.10F * (level - 2.0F), 0.06F * (level - 2.0F)), level, glm::vec3(1, 0, 0));
                box(line, {-1.45F, -0.015F, -0.015F}, {1.45F, 0.015F, 0.015F}, 1.0F, strand);
                box(line, {-0.7F, -0.07F, -0.02F}, {-0.66F, 0.07F, 0.02F}, 1.0F, strand);
                box(line, {0.5F, -0.07F, -0.02F}, {0.54F, 0.07F, 0.02F}, 1.0F, strand);
            }
            break;
        }
        case PropKind::Sandbags:
            for (int row = 0; row < 3; ++row) for (int i = 0; i < 3 - row % 2; ++i) {
                const float across = static_cast<float>(i) * 0.72F - 0.72F + static_cast<float>(row % 2) * 0.36F, up = static_cast<float>(row) * 0.25F;
                box(tilted({across, up - 0.05F, 0}, 0.08F * static_cast<float>((i * 7 + row * 3) % 5 - 2), 0.0F), {-0.35F, 0.0F, -0.22F}, {0.35F, 0.26F, 0.22F}, 0.82F,
                    glm::vec3(0.52F, 0.43F, 0.31F) * (0.85F + 0.1F * static_cast<float>((i + row) % 3)));
            }
            break;
        case PropKind::Rubble:
            for (int i = 0; i < 8; ++i) { // loose bricks and broken stone
                const float turn = static_cast<float>(i) * 2.4F, reach = 0.25F + static_cast<float>(i * 5 % 8) * 0.14F, size = 0.15F + static_cast<float>(i * 3 % 4) * 0.06F;
                box(tilted({std::cos(turn) * reach, -0.06F, std::sin(turn) * reach}, turn * 1.7F, 0.12F * static_cast<float>(i % 3 - 1)), {-size * 1.5F, 0.0F, -size}, {size * 1.5F, size * 1.2F, size}, 0.9F,
                    i % 3 == 0 ? glm::vec3(0.50F, 0.47F, 0.45F) : glm::vec3(0.56F, 0.28F, 0.22F) * (0.8F + 0.1F * static_cast<float>(i % 4)));
            }
            break;
        case PropKind::ScrapHeap: {
            const glm::vec3 rust{0.60F, 0.30F, 0.17F}, steel{0.46F, 0.47F, 0.51F};
            for (int i = 0; i < 6; ++i) {
                const float turn = static_cast<float>(i) * 1.9F;
                box(tilted({std::cos(turn) * 0.32F, 0.0F, std::sin(turn) * 0.32F}, turn, 0.25F + 0.16F * static_cast<float>(i % 4)), {-0.42F, 0.0F, -0.24F}, {0.42F, 0.07F + 0.05F * static_cast<float>(i % 3), 0.24F}, 0.9F,
                    i % 2 == 0 ? rust : steel);
            }
            box(tilted({0.1F, 0.0F, 0.0F}, 0.7F, -0.5F), {-0.05F, 0.0F, -0.05F}, {0.05F, 1.15F, 0.05F}, 1.0F, rust * 0.8F);
            break;
        }
        case PropKind::Machine: { // a tilted cabinet, one light still blinking on reserve power
            const auto body = tilted({0, -0.12F, 0}, 0.0F, 0.13F);
            box(body, {-0.36F, 0.0F, -0.42F}, {0.36F, 1.65F, 0.42F}, 0.96F, {0.30F, 0.33F, 0.36F});
            box(body, {0.34F, 1.02F, -0.32F}, {0.39F, 1.48F, 0.32F}, 1.0F, {0.07F, 0.10F, 0.11F});
            for (int i = 0; i < 3; ++i) box(body, {0.34F, 0.28F + 0.2F * static_cast<float>(i), -0.30F}, {0.40F, 0.40F + 0.2F * static_cast<float>(i), 0.20F}, 1.0F, {0.44F, 0.46F, 0.48F});
            box(body, {0.38F, 1.30F, -0.22F}, {0.42F, 1.38F, -0.08F}, 1.0F, {0.30F, 1.0F, 0.55F}, true);
            box(body, {0.38F, 1.12F, -0.22F}, {0.42F, 1.17F, 0.16F}, 1.0F, {1.0F, 0.55F, 0.12F}, true);
            break;
        }
        case PropKind::Wreck: { // a burnt-out car on its rims
            const glm::vec3 paint{0.46F, 0.25F, 0.17F}, dark{0.13F, 0.11F, 0.12F};
            const auto body = tilted({0, 0.12F, 0}, 0.0F, 0.05F);
            box(body, {-1.75F, 0.12F, -0.74F}, {1.75F, 0.62F, 0.74F}, 0.95F, paint);
            box(body, {-0.95F, 0.62F, -0.66F}, {0.75F, 1.12F, 0.66F}, 0.74F, dark);
            box(body, {-0.80F, 1.08F, -0.52F}, {0.58F, 1.18F, 0.52F}, 0.95F, paint * 0.8F);
            for (const float end : {-1.1F, 1.1F}) for (const float side : {-0.72F, 0.72F})
                box(body, {end - 0.28F, -0.16F, side - 0.10F}, {end + 0.28F, 0.36F, side + 0.10F}, 0.9F, dark);
            break;
        }
        case PropKind::Lamp: {
            const auto pole = tilted({0, -0.3F, 0}, 0.0F, 0.11F);
            box(pole, {-0.07F, 0.0F, -0.07F}, {0.07F, 3.9F, 0.07F}, 0.75F, {0.27F, 0.25F, 0.28F});
            box(glm::rotate(glm::translate(pole, glm::vec3(0, 3.85F, 0)), -1.9F, glm::vec3(0, 0, 1)), {-0.05F, 0.0F, -0.05F}, {0.05F, 1.1F, 0.05F}, 0.9F, {0.27F, 0.25F, 0.28F});
            break;
        }
        case PropKind::Crystal:
            for (int i = 0; i < 5; ++i) {
                const float turn = static_cast<float>(i) * 1.2566F, tall = i == 0 ? 1.5F : 0.65F + static_cast<float>(i % 3) * 0.22F;
                box(tilted({0, -0.1F, 0}, turn, i == 0 ? 0.08F : 0.65F), {-0.15F, 0.0F, -0.15F}, {0.15F, tall, 0.15F}, 0.12F,
                    i % 2 == 0 ? glm::vec3(0.36F, 0.90F, 0.96F) : glm::vec3(0.22F, 0.66F, 0.80F), true);
            }
            break;
        }
    }
    void beacon(glm::vec3 base, bool active) {
        const auto root = glm::translate(glm::mat4(1.0F), base);
        box(root, {-0.30F, -0.3F, -0.30F}, {0.30F, 0.14F, 0.30F}, 0.7F, {0.24F, 0.22F, 0.27F});
        box(root, {-0.07F, 0.1F, -0.07F}, {0.07F, 1.25F, 0.07F}, 0.8F, {0.70F, 0.66F, 0.62F});
        box(root, {-0.17F, 1.2F, -0.17F}, {0.17F, 1.60F, 0.17F}, 0.6F, active ? glm::vec3(0.55F, 1.0F, 1.0F) : glm::vec3(0.25F, 0.62F, 0.70F), true);
    }
    // The terrain tool in the player's hand; space is right, up, and toward the viewer.
    void tool(const glm::mat4& hand, bool working, double time) {
        const glm::vec3 shell{0.74F, 0.70F, 0.67F}, dark{0.20F, 0.18F, 0.22F}, red{0.78F, 0.12F, 0.09F};
        const auto along = glm::rotate(hand, -1.5708F, glm::vec3(1, 0, 0)); // model +Y points away
        box(along, {-0.055F, -0.10F, -0.06F}, {0.055F, 0.26F, 0.06F}, 0.85F, shell);
        box(along, {-0.065F, 0.02F, -0.07F}, {0.065F, 0.09F, 0.07F}, 1.0F, red);
        box(along, {-0.032F, 0.22F, -0.032F}, {0.032F, 0.42F, 0.032F}, 0.9F, dark);
        box(hand, {-0.03F, -0.20F, 0.00F}, {0.03F, -0.04F, 0.07F}, 1.0F, dark);
        for (int i = 0; i < 3; ++i) {
            const float turn = static_cast<float>(i) * 2.0944F + static_cast<float>(working ? std::fmod(time * 14.0, 6.2832) : 0.0);
            box(glm::rotate(along, turn, glm::vec3(0, 1, 0)), {0.030F, 0.36F, -0.014F}, {0.062F, 0.50F, 0.014F}, 0.6F, shell);
        }
        box(along, {-0.022F, 0.40F, -0.022F}, {0.022F, 0.46F, 0.022F}, 1.0F, working ? glm::vec3(1.0F, 0.85F, 0.55F) : glm::vec3(0.75F, 0.20F, 0.10F), true);
    }
    // Held the same way as the tool. The muzzle sits at the far end of +Y.
    void gun(glm::mat4 hand, Tool which, float recoil, bool flash, float ready, double time) {
        const glm::vec3 steel{0.58F, 0.58F, 0.63F}, dark{0.17F, 0.16F, 0.20F}, grip{0.34F, 0.17F, 0.12F}, red{0.78F, 0.12F, 0.09F};
        hand = glm::rotate(glm::translate(hand, glm::vec3(0, recoil * 0.03F, recoil * 0.10F)), recoil * 0.30F, glm::vec3(1, 0, 0));
        const auto along = glm::rotate(hand, -1.5708F, glm::vec3(1, 0, 0));
        const auto handle = glm::rotate(glm::translate(hand, glm::vec3(0, -0.02F, 0.02F)), 0.30F, glm::vec3(1, 0, 0));
        box(handle, {-0.028F, -0.20F, -0.03F}, {0.028F, 0.0F, 0.045F}, 0.85F, grip);
        float muzzle = 0.5F, size = 0.06F;
        glm::vec3 fire{1.0F, 0.80F, 0.40F};
        switch (which) {
        case Tool::Revolver:
            box(along, {-0.034F, -0.06F, -0.045F}, {0.034F, 0.14F, 0.050F}, 0.95F, steel);
            for (int i = 0; i < 3; ++i) // the cylinder turns as it recovers
                box(glm::rotate(along, (static_cast<float>(i) + ready * 1.0F) * 1.0472F, glm::vec3(0, 1, 0)), {-0.058F, 0.0F, -0.026F}, {0.058F, 0.11F, 0.026F}, 1.0F, dark);
            box(along, {-0.022F, 0.13F, 0.004F}, {0.022F, 0.46F, 0.046F}, 0.9F, steel);
            box(along, {-0.016F, 0.13F, -0.030F}, {0.016F, 0.36F, 0.002F}, 0.8F, dark);
            box(along, {-0.006F, 0.41F, 0.044F}, {0.006F, 0.45F, 0.068F}, 0.7F, red);
            muzzle = 0.47F;
            break;
        case Tool::Shotgun:
            box(along, {-0.042F, -0.16F, -0.055F}, {0.042F, 0.16F, 0.050F}, 0.95F, dark);
            for (const float side : {-0.026F, 0.026F}) box(along, {side - 0.024F, 0.14F, 0.0F}, {side + 0.024F, 0.60F, 0.048F}, 0.95F, steel);
            { const float pump = ready < 0.6F ? std::sin(ready / 0.6F * 3.1416F) * 0.12F : 0.0F; // racked after each shot
              box(along, {-0.046F, 0.30F - pump, -0.055F}, {0.046F, 0.46F - pump, 0.002F}, 0.92F, grip); }
            box(along, {-0.044F, 0.05F, 0.046F}, {0.044F, 0.11F, 0.058F}, 1.0F, red);
            muzzle = 0.61F; size = 0.13F;
            break;
        case Tool::Nailgun:
            box(along, {-0.065F, -0.12F, -0.060F}, {0.065F, 0.20F, 0.060F}, 0.9F, {0.72F, 0.55F, 0.16F});
            box(along, {-0.050F, -0.08F, -0.20F}, {0.050F, 0.06F, -0.05F}, 0.9F, dark);
            for (int i = 0; i < 4; ++i)
                box(glm::rotate(along, static_cast<float>(i) * 1.5708F + static_cast<float>(recoil > 0.02F ? std::fmod(time * 22.0, 6.2832) : 0.0), glm::vec3(0, 1, 0)), {0.018F, 0.18F, -0.012F}, {0.042F, 0.46F, 0.012F}, 1.0F, steel);
            muzzle = 0.47F; size = 0.05F;
            break;
        case Tool::Railgun:
            box(along, {-0.050F, -0.20F, -0.060F}, {0.050F, 0.18F, 0.055F}, 0.95F, dark);
            for (const float side : {-0.042F, 0.042F}) box(along, {side - 0.014F, 0.10F, -0.035F}, {side + 0.014F, 0.74F, 0.035F}, 0.8F, steel);
            for (int i = 0; i < 5; ++i) { // coils light one by one while it charges
                const bool lit = ready * 5.0F >= static_cast<float>(i) + 0.99F;
                box(along, {-0.020F, 0.20F + 0.10F * static_cast<float>(i), -0.020F}, {0.020F, 0.25F + 0.10F * static_cast<float>(i), 0.020F}, 1.0F, lit ? glm::vec3(0.45F, 0.90F, 1.0F) : glm::vec3(0.12F, 0.16F, 0.20F), lit);
            }
            box(along, {-0.020F, -0.06F, 0.055F}, {0.020F, 0.12F, 0.095F}, 1.0F, steel);
            muzzle = 0.76F; size = 0.12F; fire = {0.45F, 0.85F, 1.0F};
            break;
        case Tool::Launcher:
            box(along, {-0.075F, -0.26F, -0.050F}, {0.075F, 0.46F, 0.100F}, 1.0F, {0.30F, 0.33F, 0.27F});
            box(along, {-0.092F, 0.40F, -0.067F}, {0.092F, 0.54F, 0.117F}, 1.0F, dark);
            box(along, {-0.090F, -0.36F, -0.065F}, {0.090F, -0.24F, 0.115F}, 0.8F, dark);
            box(along, {-0.078F, 0.10F, -0.053F}, {0.078F, 0.15F, 0.103F}, 1.0F, red);
            box(along, {0.075F, 0.02F, 0.06F}, {0.115F, 0.14F, 0.13F}, 1.0F, steel);
            if (ready >= 0.99F) box(along, {-0.045F, 0.46F, -0.020F}, {0.045F, 0.60F, 0.070F}, 0.1F, red);
            muzzle = 0.58F; size = 0.16F;
            break;
        default: break;
        }
        if (flash) for (int i = 0; i < 3; ++i) { // crossed spikes
            const auto spike = glm::rotate(glm::translate(along, glm::vec3(0, muzzle, 0.02F)), static_cast<float>(i) * 1.0472F + recoil, glm::vec3(0, 1, 0));
            box(spike, {-size, size * 0.3F, -size * 0.18F}, {size, size * 1.1F, size * 0.18F}, 0.2F, fire, true);
            box(spike, {-size * 0.3F, 0.0F, -size * 0.3F}, {size * 0.3F, size * 2.6F, size * 0.3F}, 0.1F, {1.0F, 0.97F, 0.88F}, true);
        }
    }
    void creature(const Creature& c, glm::vec3 base) {
        exposure = c.exposure;
        const bool flash = c.hurt > 0.0;
        const auto tint = [flash](glm::vec3 color) { return flash ? glm::vec3(1.0F, 0.92F, 0.88F) : color; };
        // Model space faces +X, matching the creature's yaw.
        const glm::mat4 root = glm::rotate(glm::translate(glm::mat4(1.0F), base), -static_cast<float>(c.yaw), glm::vec3(0, 1, 0));
        const auto joint = [](const glm::mat4& parent, glm::vec3 at, float angle) {
            return glm::rotate(glm::translate(parent, at), angle, glm::vec3(0, 0, 1));
        };
        if (c.kind == CreatureKind::Husk) {
            const glm::vec3 flesh = tint({0.60F, 0.50F, 0.45F}), gore = tint({0.45F, 0.05F, 0.05F}), bone = tint({0.80F, 0.76F, 0.66F});
            const float swing = std::sin(static_cast<float>(c.stride) * 3.2F) * 0.65F;
            const float attack = c.windup > 0.0 ? 2.5F : 1.15F; // arms rise before a hit
            for (const float side : {-1.0F, 1.0F}) {
                const auto leg = joint(root, {0, 0.85F, side * 0.14F}, swing * side);
                box(leg, {-0.09F, -0.85F, -0.09F}, {0.09F, 0.05F, 0.09F}, 1.35F, flesh, flash);
                const auto arm = joint(root, {0.08F, 1.45F, side * 0.33F}, attack - swing * side * 0.25F);
                box(arm, {-0.07F, -0.72F, -0.07F}, {0.07F, 0.06F, 0.07F}, 1.2F, flesh, flash);
                box(arm, {-0.09F, -0.95F, -0.08F}, {0.09F, -0.70F, 0.08F}, 1.2F, gore, flash); // bloody claws
            }
            const auto torso = joint(root, {0, 0.80F, 0}, -0.22F);
            box(torso, {-0.13F, 0.0F, -0.17F}, {0.13F, 0.75F, 0.17F}, 1.65F, flesh, flash);
            box(torso, {0.12F, 0.25F, -0.09F}, {0.21F, 0.56F, 0.09F}, 1.0F, gore, flash); // open chest
            const auto head = joint(torso, {0.06F, 0.74F, 0}, 0.14F);
            box(head, {-0.15F, 0.0F, -0.14F}, {0.19F, 0.33F, 0.14F}, 0.82F, bone, flash);
            for (const float side : {-1.0F, 1.0F}) {
                box(head, {0.14F, 0.14F, side * 0.07F - 0.035F}, {0.20F, 0.20F, side * 0.07F + 0.035F}, 1.0F, {1.0F, 0.18F, 0.06F}, true);
                box(head, {-0.10F, 0.28F, side * 0.13F - 0.035F}, {-0.01F, 0.56F, side * 0.13F + 0.035F}, 0.1F, bone, flash);
            }
        } else {
            const float bob = std::sin(static_cast<float>(c.stride) * 2.4F) * 0.08F;
            const bool charging = c.windup > 0.0;
            const auto body = glm::translate(root, {0, 0.40F + bob, 0});
            const glm::vec3 iron = tint({0.22F, 0.20F, 0.24F});
            const float heat = charging ? 0.27F : 0.18F; // the core swells before a shot
            box(body, {-heat, -heat, -heat}, {heat, heat, heat}, 1.0F, charging ? glm::vec3(1.0F, 0.95F, 0.75F) : glm::vec3(1.0F, 0.45F, 0.08F), true);
            box(body, {-0.27F, 0.20F, -0.27F}, {0.27F, 0.46F, 0.27F}, 0.25F, iron, flash);
            for (int i = 0; i < 4; ++i) { // slowly turning shards form a broken cage
                const auto shard = glm::rotate(body, static_cast<float>(c.stride) * 1.3F + static_cast<float>(i) * 1.5708F, glm::vec3(0, 1, 0));
                box(shard, {0.30F, -0.42F, -0.07F}, {0.40F, 0.16F, 0.07F}, 0.5F, iron, flash);
            }
        }
    }
};
// Turns a model's +Y toward a direction.
glm::mat4 upright(const glm::mat4& at,glm::vec3 direction) {
    const glm::vec3 side=glm::normalize(glm::cross(direction,std::abs(direction.y)>0.95F?glm::vec3(1,0,0):glm::vec3(0,1,0)));
    return at*glm::mat4(glm::vec4(side,0),glm::vec4(direction,0),glm::vec4(glm::cross(side,direction),0),glm::vec4(0,0,0,1));
}
// Eight by eight item icons; the first bit is the left pixel.
constexpr std::array<std::array<std::uint8_t, 8>, ItemCount> Icons = {{
    {0x00,0x18,0x3C,0x7E,0x7E,0xFF,0xFF,0x00}, {0x00,0x3C,0x7E,0xFF,0xDF,0xFB,0x7E,0x3C}, {0x10,0x38,0x38,0x7C,0x7E,0x3E,0x3C,0x18},
    {0x3C,0x3C,0x18,0x18,0x18,0x18,0x3C,0x7E}, {0x06,0x08,0x3C,0x7E,0x7E,0x7E,0x7E,0x3C}, {0x60,0xF8,0xFE,0x7F,0x3E,0x7F,0xEE,0x44},
    {0x5A,0xFF,0x7E,0xE7,0xE7,0x7E,0xFF,0x5A}, {0x3C,0x3C,0xFF,0xFF,0xFF,0xFF,0x3C,0x3C}, {0xF0,0xFC,0xFE,0xFF,0xFE,0xFC,0xF0,0x00},
    {0x66,0xFF,0xFF,0xFF,0x7E,0x7E,0x3C,0x18}, {0x7E,0x7E,0x3C,0x7E,0x00,0x24,0x66,0x24},
    {0x00,0x7F,0xFF,0xF8,0x70,0xE0,0xC0,0x00}, {0x00,0xFF,0xFF,0x7E,0xE0,0xC0,0x00,0x00}, {0x00,0xFC,0xFF,0xFC,0x78,0x78,0x30,0x00},
    {0x18,0xFF,0xD5,0xFF,0x70,0x60,0x40,0x00}, {0x00,0xFC,0xFF,0xFF,0xFC,0x50,0x40,0x00}}};
constexpr std::array<glm::vec3, ItemCount> IconColors = {{{0.62F,0.34F,0.22F}, {0.90F,0.46F,0.20F}, {0.36F,0.88F,0.94F}, {0.55F,0.95F,0.95F}, {0.95F,0.25F,0.14F},
    {0.66F,0.50F,0.42F}, {0.35F,0.85F,0.45F}, {0.95F,0.92F,0.90F}, {0.80F,0.74F,0.30F}, {0.60F,0.64F,0.74F}, {0.95F,0.55F,0.18F},
    {0.72F,0.72F,0.78F}, {0.82F,0.42F,0.26F}, {0.92F,0.72F,0.22F}, {0.45F,0.85F,1.0F}, {0.52F,0.60F,0.42F}}};
struct UiVertexData { float x, y, r, g, b, a; };
constexpr glm::vec4 Ink{0.96F, 0.95F, 0.93F, 1.0F};
constexpr glm::vec4 Muted{0.62F, 0.57F, 0.57F, 1.0F};
constexpr glm::vec4 Accent{1.0F, 0.20F, 0.13F, 1.0F};
constexpr glm::vec4 Panel{0.02F, 0.01F, 0.015F, 0.78F};

std::array<glm::vec4, 6> planes(const glm::mat4& matrix) {
    const auto t = glm::transpose(matrix);
    return {t[3]+t[0],t[3]-t[0],t[3]+t[1],t[3]-t[1],t[3]+t[2],t[3]-t[2]};
}
bool visible(const std::array<glm::vec4,6>& frustum, glm::vec3 lo, glm::vec3 hi) {
    for (const auto p : frustum) {
        const glm::vec3 v{p.x>=0?hi.x:lo.x, p.y>=0?hi.y:lo.y, p.z>=0?hi.z:lo.z};
        if (glm::dot(glm::vec3(p), v) + p.w < 0) return false;
    }
    return true;
}
}

struct Renderer::Impl {
    GLuint terrainProgram{}, skyProgram{}, postProgram{}, uiProgram{}, lineProgram{}, modelProgram{}, tiles{};
    GLuint framebuffer{}, colorTexture{}, depthBuffer{};
    GLuint uiVao{}, uiVbo{}, lineVao{}, lineVbo{}, screenVao{}, modelVao{}, modelVbo{};
    int sceneWidth{}, sceneHeight{};
    // Uniforms shared by the terrain and model programs.
    struct SceneLocations { GLint vp{}, eye{}, snap{}, lamps{}, horizon{}, zenith{}, day{}, range{}, key{}, offset{}; };
    SceneLocations terrainLocations, modelLocations, characterLocations;
    GLint skyInverseLocation{}, skySunLocation{}, skyHorizonLocation{}, skyZenithLocation{};
    GLint postLevelsLocation{}, postDitherLocation{};
    GLint uiSizeLocation{}, lineVpLocation{};
    std::unordered_map<ChunkPos, GpuMesh, ChunkHash> meshes;
    std::vector<UiVertexData> ui;
    std::vector<ModelVertex> models;
    GLuint characterProgram{}, characterVao{}, characterVbo{}, characterEbo{}, characterSkin{};
    GLint bonesLocation{}, exposureLocation{};
    GLsizei characterCount = 0;
    RenderStats statistics;
    // Low-detail landscape beyond the streamed columns, drawn as 16-unit patches.
    static constexpr int FarReach = 20, FarStep = 8, FarSide = FarReach * 2 * ChunkSize / FarStep + 3;
    Terrain terrain;
    GLuint farVao{}, farVbo{}, farEbo{};
    GLsizei farCount = 0;
    std::vector<Ruin> farRuins;
    GLuint skylineVao{}, skylineVbo{};
    GLsizei skylineCount = 0;
    ChunkPos farCenter{};
    bool farBuilt = false, farHoles = true; // holes: which columns are resident has changed

    explicit Impl(const Terrain& source) : terrain(source) {}

    ~Impl() {
        glDeleteProgram(terrainProgram); glDeleteProgram(uiProgram); glDeleteProgram(lineProgram);
        glDeleteProgram(modelProgram); glDeleteBuffers(1,&modelVbo); glDeleteVertexArrays(1,&modelVao);
        glDeleteProgram(characterProgram); glDeleteVertexArrays(1,&characterVao); glDeleteTextures(1,&characterSkin);
        glDeleteBuffers(1,&characterVbo); glDeleteBuffers(1,&characterEbo);
        glDeleteProgram(skyProgram); glDeleteProgram(postProgram); glDeleteVertexArrays(1,&screenVao);
        glDeleteBuffers(1,&skylineVbo); glDeleteVertexArrays(1,&skylineVao);
        glDeleteBuffers(1,&farVbo); glDeleteBuffers(1,&farEbo); glDeleteVertexArrays(1,&farVao);
        glDeleteTextures(1,&tiles); glDeleteTextures(1,&colorTexture);
        glDeleteRenderbuffers(1,&depthBuffer); glDeleteFramebuffers(1,&framebuffer);
        glDeleteBuffers(1,&uiVbo); glDeleteBuffers(1,&lineVbo);
        glDeleteVertexArrays(1,&uiVao); glDeleteVertexArrays(1,&lineVao);
    }
    void initialize() {
        terrainProgram = program(WorldVertex, WorldFragment);
        modelProgram = program(ModelVertexShader, ModelFragment);
        characterProgram = program(CharacterVertexShader, CharacterFragment);
        skyProgram = program(ScreenVertex, SkyFragment);
        postProgram = program(ScreenVertex, PostFragment);
        uiProgram = program(UiVertex, UiFragment);
        lineProgram = program(LineVertex, LineFragment);
        const auto locate = [](GLuint id) {
            const auto at = [id](const char* name) { return glGetUniformLocation(id, name); };
            return SceneLocations{at("uViewProjection"), at("uEye"), at("uSnap"), at("uLamps"), at("uHorizon"), at("uZenith"),
                                  at("uDaylight"), at("uFogRange"), at("uKey"), at("uOffset")};
        };
        terrainLocations = locate(terrainProgram);
        modelLocations = locate(modelProgram);
        characterLocations = locate(characterProgram);
        bonesLocation = glGetUniformLocation(characterProgram,"uBones");
        exposureLocation = glGetUniformLocation(characterProgram,"uExposure");
        glUseProgram(characterProgram);
        glUniform1i(glGetUniformLocation(characterProgram,"uSkin"),0);
        skyInverseLocation = glGetUniformLocation(skyProgram,"uInverseView");
        skySunLocation = glGetUniformLocation(skyProgram,"uSun");
        skyHorizonLocation = glGetUniformLocation(skyProgram,"uHorizon");
        skyZenithLocation = glGetUniformLocation(skyProgram,"uZenith");
        postLevelsLocation = glGetUniformLocation(postProgram,"uLevels");
        postDitherLocation = glGetUniformLocation(postProgram,"uDither");
        glUseProgram(postProgram);
        glUniform1i(glGetUniformLocation(postProgram,"uScene"),0);
        uiSizeLocation = glGetUniformLocation(uiProgram,"uSize");
        lineVpLocation = glGetUniformLocation(lineProgram,"uViewProjection");
        glUseProgram(terrainProgram);
        glUniform1i(glGetUniformLocation(terrainProgram,"uTiles"),0);
        const auto pixels = tilePixels();
        glGenTextures(1,&tiles); glBindTexture(GL_TEXTURE_2D_ARRAY,tiles);
        glPixelStorei(GL_UNPACK_ALIGNMENT,1);
        glTexImage3D(GL_TEXTURE_2D_ARRAY,0,GL_RGB8,16,16,static_cast<GLsizei>(MaterialCount),0,GL_RGB,GL_UNSIGNED_BYTE,pixels.data());
        glTexParameteri(GL_TEXTURE_2D_ARRAY,GL_TEXTURE_MIN_FILTER,GL_NEAREST_MIPMAP_NEAREST);
        glGenerateMipmap(GL_TEXTURE_2D_ARRAY); // hard texels up close, less shimmer far away
        glTexParameteri(GL_TEXTURE_2D_ARRAY,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D_ARRAY,GL_TEXTURE_WRAP_S,GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D_ARRAY,GL_TEXTURE_WRAP_T,GL_REPEAT);
        glGenVertexArrays(1,&uiVao); glGenBuffers(1,&uiVbo);
        glBindVertexArray(uiVao); glBindBuffer(GL_ARRAY_BUFFER,uiVbo);
        glEnableVertexAttribArray(0); glEnableVertexAttribArray(1);
        glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,sizeof(UiVertexData),nullptr);
        glVertexAttribPointer(1,4,GL_FLOAT,GL_FALSE,sizeof(UiVertexData),reinterpret_cast<void*>(2*sizeof(float)));
        glGenVertexArrays(1,&lineVao); glGenBuffers(1,&lineVbo);
        glBindVertexArray(lineVao); glBindBuffer(GL_ARRAY_BUFFER,lineVbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,sizeof(glm::vec3),nullptr);
        glGenVertexArrays(1,&modelVao); glGenBuffers(1,&modelVbo);
        glBindVertexArray(modelVao); glBindBuffer(GL_ARRAY_BUFFER,modelVbo);
        modelLayout();
        glGenVertexArrays(1,&skylineVao); glGenBuffers(1,&skylineVbo);
        glBindVertexArray(skylineVao); glBindBuffer(GL_ARRAY_BUFFER,skylineVbo); modelLayout();
        glGenVertexArrays(1,&farVao); glGenBuffers(1,&farVbo); glGenBuffers(1,&farEbo);
        glBindVertexArray(farVao); glBindBuffer(GL_ARRAY_BUFFER,farVbo); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,farEbo);
        glEnableVertexAttribArray(0); glEnableVertexAttribArray(1);
        glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,sizeof(FarVertex),nullptr);
        glVertexAttribPointer(1,4,GL_UNSIGNED_BYTE,GL_FALSE,sizeof(FarVertex),reinterpret_cast<void*>(sizeof(glm::vec3)));
        glGenVertexArrays(1,&screenVao);
        glGenFramebuffers(1,&framebuffer); glGenTextures(1,&colorTexture);
        glGenRenderbuffers(1,&depthBuffer);
        ui.reserve(70'000);
    }
    void resize(int w, int h) {
        if (w==sceneWidth && h==sceneHeight) return;
        sceneWidth=w; sceneHeight=h;
        glBindTexture(GL_TEXTURE_2D,colorTexture);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGB8,w,h,0,GL_RGB,GL_UNSIGNED_BYTE,nullptr);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        glBindRenderbuffer(GL_RENDERBUFFER,depthBuffer);
        glRenderbufferStorage(GL_RENDERBUFFER,GL_DEPTH_COMPONENT24,w,h);
        glBindFramebuffer(GL_FRAMEBUFFER,framebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,colorTexture,0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_RENDERBUFFER,depthBuffer);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
            throw std::runtime_error("Scene framebuffer is incomplete");
    }
    void rect(float x,float y,float w,float h,glm::vec4 color) {
        auto v=[&](float vx,float vy) { return UiVertexData{vx,vy,color.r,color.g,color.b,color.a}; };
        ui.insert(ui.end(),{v(x,y),v(x+w,y),v(x+w,y+h),v(x,y),v(x+w,y+h),v(x,y+h)});
    }
    void text(float x,float y,std::string_view value,float size=2.0F,glm::vec4 color=Ink) {
        const float start=x;
        for(char c:value) {
            if(c=='\n') { y+=10*size; x=start; continue; }
            const auto rows=glyph(c);
            for(int row=0;row<7;++row) for(int column=0;column<5;++column)
                if(rows[static_cast<std::size_t>(row)]&(1U<<(4-column))) rect(x+column*size,y+row*size,size,size,color);
            x+=6*size;
        }
    }
    void centered(float center,float y,std::string_view value,float size=2.0F,glm::vec4 color=Ink) {
        text(center-static_cast<float>(value.size())*3*size,y,value,size,color);
    }
    // Ring on the ground showing where and how widely the tool works.
    void ring(const RayHit& target, double radius, glm::dvec3 origin, const glm::mat4& vp) {
        constexpr std::size_t Segments = 28;
        const glm::vec3 normal(target.normal), center(target.position + target.normal * 0.12 - origin);
        const glm::vec3 u = glm::normalize(glm::cross(normal, std::abs(normal.y) < 0.9F ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0)));
        const glm::vec3 v = glm::cross(normal, u);
        std::array<glm::vec3, Segments> points{};
        for (std::size_t i = 0; i < Segments; ++i) {
            const float angle = static_cast<float>(i) / Segments * 6.2832F;
            points[i] = center + (u * std::cos(angle) + v * std::sin(angle)) * static_cast<float>(radius);
        }
        glUseProgram(lineProgram); glUniformMatrix4fv(lineVpLocation,1,GL_FALSE,glm::value_ptr(vp));
        glBindVertexArray(lineVao); glBindBuffer(GL_ARRAY_BUFFER,lineVbo);
        glBufferData(GL_ARRAY_BUFFER,sizeof(points),points.data(),GL_STREAM_DRAW);
        glDisable(GL_DEPTH_TEST); // readable across uneven ground
        glDrawArrays(GL_LINE_LOOP,0,static_cast<GLsizei>(Segments));
        glEnable(GL_DEPTH_TEST);
    }
    // Rebuilds heights when the player has moved far enough, and the patch list whenever
    // streaming changes which columns are covered by detailed terrain.
    void updateFar(ChunkPos center) {
        const bool moved = !farBuilt || std::abs(center.x - farCenter.x) > 3 || std::abs(center.z - farCenter.z) > 3;
        if (!moved && !farHoles) return;
        const auto index = [](int i, int j) { return static_cast<std::size_t>(j * FarSide + i); };
        glBindVertexArray(farVao);
        if (moved) {
            farCenter = center;
            farBuilt = true;
            farRuins = terrain.ruins((center.x - FarReach) * ChunkSize, (center.z - FarReach) * ChunkSize, (center.x + FarReach) * ChunkSize, (center.z + FarReach) * ChunkSize);
            const double baseX = (center.x - FarReach) * ChunkSize, baseZ = (center.z - FarReach) * ChunkSize;
            std::vector<double> heights(static_cast<std::size_t>(FarSide * FarSide));
            for (int j = 0; j < FarSide; ++j) for (int i = 0; i < FarSide; ++i) {
                const double x = std::clamp(baseX + i * FarStep, -1.0 * WorldLimit, 1.0 * WorldLimit);
                const double z = std::clamp(baseZ + j * FarStep, -1.0 * WorldLimit, 1.0 * WorldLimit);
                heights[index(i, j)] = terrain.height(x, z);
            }
            // The second copy sits lower and forms skirts that hide the change in detail.
            std::vector<FarVertex> vertices(heights.size() * 2);
            for (int j = 0; j < FarSide; ++j) for (int i = 0; i < FarSide; ++i) {
                const double h = heights[index(i, j)];
                const double sx = (heights[index(std::min(i + 1, FarSide - 1), j)] - heights[index(std::max(i - 1, 0), j)]) / (2.0 * FarStep);
                const double sz = (heights[index(i, std::min(j + 1, FarSide - 1))] - heights[index(i, std::max(j - 1, 0))]) / (2.0 * FarStep);
                const auto material = static_cast<std::uint8_t>(terrain.surface(baseX + i * FarStep, baseZ + j * FarStep, std::sqrt(sx * sx + sz * sz) * 1.6));
                FarVertex v{{static_cast<float>(i * FarStep + 1) * Vertex::Scale, static_cast<float>(h) * Vertex::Scale,
                             static_cast<float>(j * FarStep + 1) * Vertex::Scale}, {material, 255, 0, 0}};
                vertices[index(i, j)] = v;
                v.position.y -= 9.0F * Vertex::Scale;
                vertices[index(i, j) + heights.size()] = v;
            }
            glBindBuffer(GL_ARRAY_BUFFER,farVbo); fill(GL_ARRAY_BUFFER, vertices, GL_STATIC_DRAW);
        }
        farHoles = false;
        updateSkyline();
        std::vector<std::uint32_t> indices;
        indices.reserve(60'000);
        constexpr int Per = ChunkSize / FarStep;
        const auto lowered = static_cast<std::uint32_t>(FarSide * FarSide);
        const auto covered = [&](int px, int pz) { return meshes.contains({farCenter.x - FarReach + px, farCenter.z - FarReach + pz}); };
        for (int pz = 0; pz < FarReach * 2; ++pz) for (int px = 0; px < FarReach * 2; ++px) {
            if (covered(px, pz)) continue;
            for (int j = pz * Per; j < (pz + 1) * Per; ++j) for (int i = px * Per; i < (px + 1) * Per; ++i) {
                const auto a = static_cast<std::uint32_t>(index(i, j)), b = a + 1, c = a + static_cast<std::uint32_t>(FarSide), d = c + 1;
                indices.insert(indices.end(), {a, c, b, c, d, b});
            }
            const auto skirt = [&](int i0, int j0, int i1, int j1) {
                const auto a = static_cast<std::uint32_t>(index(i0, j0)), b = static_cast<std::uint32_t>(index(i1, j1));
                indices.insert(indices.end(), {a, b, a + lowered, b, b + lowered, a + lowered, a, a + lowered, b, b, a + lowered, b + lowered});
            };
            for (int k = 0; k < Per; ++k) {
                const int i = px * Per, j = pz * Per;
                if (covered(px - 1, pz)) skirt(i, j + k, i, j + k + 1);
                if (covered(px + 1, pz)) skirt(i + Per, j + k, i + Per, j + k + 1);
                if (covered(px, pz - 1)) skirt(i + k, j, i + k + 1, j);
                if (covered(px, pz + 1)) skirt(i + k, j + Per, i + k + 1, j + Per);
            }
        }
        farCount = static_cast<GLsizei>(indices.size());
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,farEbo); fill(GL_ELEMENT_ARRAY_BUFFER, indices, GL_DYNAMIC_DRAW);
    }
    // Plain silhouettes stand in for tall ruins until their columns stream in.
    void updateSkyline() {
        std::vector<ModelVertex> vertices;
        ModelBuilder builder{vertices};
        const glm::dvec3 origin((farCenter.x - FarReach) * ChunkSize, 0, (farCenter.z - FarReach) * ChunkSize);
        for (const auto& ruin : farRuins) {
            if (ruin.kind == RuinKind::Mound || ruin.kind == RuinKind::Bunker) continue;
            const ChunkPos column{floorDiv(static_cast<int>(std::floor(ruin.base.x)), ChunkSize), floorDiv(static_cast<int>(std::floor(ruin.base.z)), ChunkSize)};
            if (meshes.contains(column)) continue;
            const auto& rgb = info(ruin.wall).color;
            const glm::vec3 color = glm::vec3(rgb[0], rgb[1], rgb[2]) / 255.0F * 0.85F;
            const auto at = glm::translate(glm::mat4(1.0F), glm::vec3(ruin.base - origin));
            const float x = static_cast<float>(ruin.half.x), z = static_cast<float>(ruin.half.y), tall = static_cast<float>(ruin.height);
            if (ruin.kind == RuinKind::Columns) {
                for (const float i : {-5.0F, 0.0F, 5.0F}) builder.box(at, {i - 0.8F, -4, i * 0.6F - 0.8F}, {i + 0.8F, tall * (0.5F + 0.06F * i), i * 0.6F + 0.8F}, 0.9F, color);
            } else if (ruin.kind == RuinKind::Tower) {
                builder.box(at, {-x * 0.9F, -6, -x * 0.9F}, {x * 0.9F, tall * 0.8F, x * 0.9F}, 0.92F, color);
            } else { // two uneven halves read as a broken building
                const bool split = ruin.roll & 1U;
                builder.box(at, {-x, -6, -z}, {split ? 0.0F : x, tall * 0.85F, split ? z : 0.0F}, 1.0F, color);
                builder.box(at, {split ? 0.0F : -x, -6, split ? -z : 0.0F}, {x, tall * 0.5F, z}, 1.0F, color * 0.9F);
            }
        }
        skylineCount = static_cast<GLsizei>(vertices.size());
        glBindBuffer(GL_ARRAY_BUFFER,skylineVbo); fill(GL_ARRAY_BUFFER, vertices, GL_DYNAMIC_DRAW);
    }
    void buildModels(const Creatures* scene,const Player& player,glm::dvec3 origin) {
        models.clear();
        ModelBuilder builder{models};
        const auto& beacons=player.state().beacons;
        for(std::size_t i=0;i<beacons.size();++i) if(glm::length(beacons[i]-player.feet())<200.0)
            builder.beacon(glm::vec3(beacons[i]-origin),i+1==beacons.size());
        if(!scene) return;
        for(const auto& c:scene->creatures()) builder.creature(c,glm::vec3(c.position-origin));
        builder.exposure=1.0F;
        for(const auto& shot:scene->projectiles()) {
            const auto at=glm::translate(glm::mat4(1.0F),glm::vec3(shot.position-origin));
            const auto spun=glm::rotate(at,static_cast<float>(shot.life)*9.0F,glm::normalize(glm::vec3(1,2,0.5F)));
            if(shot.kind==ShotKind::Rocket || shot.kind==ShotKind::Nail) { // these point where they fly
                const auto flying=upright(at,glm::vec3(glm::normalize(shot.velocity)));
                if(shot.kind==ShotKind::Nail) { builder.box(flying,glm::vec3(-0.02F,-0.22F,-0.02F),glm::vec3(0.02F,0.22F,0.02F),0.4F,{1.0F,0.82F,0.50F},true); continue; }
                builder.box(flying,glm::vec3(-0.10F,-0.32F,-0.10F),glm::vec3(0.10F,0.22F,0.10F),1.0F,{0.34F,0.36F,0.32F});
                builder.box(flying,glm::vec3(-0.10F,0.22F,-0.10F),glm::vec3(0.10F,0.46F,0.10F),0.1F,{0.80F,0.14F,0.10F});
                builder.box(flying,glm::vec3(-0.22F,-0.36F,-0.02F),glm::vec3(0.22F,-0.16F,0.02F),0.5F,{0.80F,0.14F,0.10F});
                builder.box(flying,glm::vec3(-0.02F,-0.36F,-0.22F),glm::vec3(0.02F,-0.16F,0.22F),0.5F,{0.80F,0.14F,0.10F});
                builder.box(flying,glm::vec3(-0.08F,-0.62F,-0.08F),glm::vec3(0.08F,-0.32F,0.08F),1.8F,{1.0F,0.65F,0.20F},true);
            } else if(shot.kind==ShotKind::Coin) {
                builder.box(glm::rotate(at,static_cast<float>(shot.life)*22.0F,glm::vec3(1,0,0.3F)),glm::vec3(-0.08F,-0.015F,-0.08F),glm::vec3(0.08F,0.015F,0.08F),1.0F,{1.0F,0.80F,0.22F},true);
            } else if(shot.kind==ShotKind::Charge) {
                builder.box(spun,glm::vec3(-0.14F,-0.2F,-0.14F),glm::vec3(0.14F,0.2F,0.14F),0.8F,{0.25F,0.22F,0.26F});
                builder.box(spun,glm::vec3(-0.16F,-0.05F,-0.16F),glm::vec3(0.16F,0.05F,0.16F),1.0F,{1.0F,0.30F,0.10F},true);
            } else builder.box(spun,glm::vec3(-0.17F),glm::vec3(0.17F),1.0F,shot.kind==ShotKind::Parried?glm::vec3(1.0F,0.97F,0.85F):glm::vec3(1.0F,0.42F,0.08F),true);
        }
        for(const auto& beam:scene->beams()) { // thins out as it fades
            const glm::vec3 to(beam.to-origin),reach(beam.from-beam.to);
            const float length=glm::length(reach),half=beam.width*std::min(1.0F,beam.life*8.0F);
            if(length>0.01F) builder.box(upright(glm::translate(glm::mat4(1.0F),to),reach/length),glm::vec3(-half,0,-half),glm::vec3(half,length,half),0.12F,beam.color,true); // narrow at the gun
        }
        for(const auto& p:scene->particles())
            builder.box(glm::translate(glm::mat4(1.0F),glm::vec3(p.position-origin)),glm::vec3(-p.size),glm::vec3(p.size),1.0F,p.color,p.glowing);
    }
    void drawModels(glm::vec3 offset) {
        if(models.empty()) return;
        glUniform3fv(modelLocations.offset,1,glm::value_ptr(offset));
        glBindVertexArray(modelVao); glBindBuffer(GL_ARRAY_BUFFER,modelVbo); fill(GL_ARRAY_BUFFER,models,GL_STREAM_DRAW);
        glDrawArrays(GL_TRIANGLES,0,static_cast<GLsizei>(models.size()));
        ++statistics.drawCalls; statistics.triangles+=models.size()/3;
    }
    void loadCharacter(const CharacterModel& model) {
        if(!characterVao) {
            glGenVertexArrays(1,&characterVao); glGenBuffers(1,&characterVbo);
            glGenBuffers(1,&characterEbo); glGenTextures(1,&characterSkin);
        }
        glBindVertexArray(characterVao);
        glBindBuffer(GL_ARRAY_BUFFER,characterVbo); fill(GL_ARRAY_BUFFER,model.vertices,GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,characterEbo); fill(GL_ELEMENT_ARRAY_BUFFER,model.indices,GL_STATIC_DRAW);
        for(GLuint i=0;i<4;++i) glEnableVertexAttribArray(i);
        const auto at=[](std::size_t offset) { return reinterpret_cast<void*>(offset); };
        glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,sizeof(CharacterVertex),nullptr);
        glVertexAttribPointer(1,3,GL_FLOAT,GL_FALSE,sizeof(CharacterVertex),at(offsetof(CharacterVertex,texture)));
        glVertexAttribPointer(2,4,GL_UNSIGNED_BYTE,GL_FALSE,sizeof(CharacterVertex),at(offsetof(CharacterVertex,bones)));
        glVertexAttribPointer(3,4,GL_UNSIGNED_BYTE,GL_TRUE,sizeof(CharacterVertex),at(offsetof(CharacterVertex,weights)));
        glBindVertexArray(0);
        glBindTexture(GL_TEXTURE_2D_ARRAY,characterSkin);
        glPixelStorei(GL_UNPACK_ALIGNMENT,1);
        glTexImage3D(GL_TEXTURE_2D_ARRAY,0,GL_RGBA8,CharacterModel::TextureSize,CharacterModel::TextureSize,model.layers,0,GL_RGBA,GL_UNSIGNED_BYTE,model.pixels.data());
        glTexParameteri(GL_TEXTURE_2D_ARRAY,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D_ARRAY,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        characterCount=static_cast<GLsizei>(model.indices.size());
    }
    void drawCharacter(const CharacterView& view,glm::vec3 feet) {
        std::array<glm::mat4,BoneCount> bones=view.pose.bones;
        for(auto& bone:bones) bone=glm::translate(glm::mat4(1.0F),feet)*bone;
        glUseProgram(characterProgram);
        glUniformMatrix4fv(bonesLocation,static_cast<GLsizei>(BoneCount),GL_FALSE,glm::value_ptr(bones[0]));
        glUniform1f(exposureLocation,view.exposure);
        glBindTexture(GL_TEXTURE_2D_ARRAY,characterSkin); glBindVertexArray(characterVao);
        glDisable(GL_CULL_FACE); // hair, sleeves, and skirts are single sheets seen from both sides
        glDrawElements(GL_TRIANGLES,characterCount,GL_UNSIGNED_SHORT,nullptr);
        glEnable(GL_CULL_FACE);
        ++statistics.drawCalls; statistics.triangles+=static_cast<std::size_t>(characterCount)/3;
    }
    void icon(float x,float y,float size,Item item,float light) {
        const auto& rows=Icons[static_cast<std::size_t>(item)];
        const auto lit=[&](int column,int row) { return column>=0 && row>=0 && column<8 && row<8 && (rows[static_cast<std::size_t>(row)]>>(7-column)&1U); };
        for(int row=0;row<8;++row) for(int column=0;column<8;++column) if(lit(column,row)) {
            // Lit from the upper left, shaded on the lower right rim.
            const float shade=!lit(column,row-1)||!lit(column-1,row)?1.0F:(!lit(column,row+1)||!lit(column+1,row)?0.55F:0.78F);
            rect(x+static_cast<float>(column)*size,y+static_cast<float>(row)*size,size,size,glm::vec4(IconColors[static_cast<std::size_t>(item)]*shade*light,1));
        }
    }
    void inventory(const Player& player,InventoryLayout layout,const HudState& state) {
        const glm::vec2 cursor=state.cursor;
        const auto panel=layout.panel();
        rect(0,0,static_cast<float>(layout.width),static_cast<float>(layout.height),{0.03F,0.0F,0.005F,0.55F});
        rect(panel.x,panel.y,panel.w,panel.h,{0.035F,0.022F,0.03F,0.95F}); rect(panel.x,panel.y,panel.w,3,Accent);
        text(panel.x+12,panel.y+16,"CARRIED",2,Ink);
        for(int page=0;page<2;++page) {
            const auto tab=layout.tab(static_cast<std::size_t>(page));
            const bool open=page==state.page;
            rect(tab.x,tab.y,tab.w,tab.h,open||tab.contains(cursor)?glm::vec4(0.30F,0.06F,0.05F,1):glm::vec4(0.09F,0.07F,0.08F,1));
            centered(tab.x+tab.w/2,tab.y+6,page==0?"GEAR":"GUNS",1.5F,open?Ink:Muted);
        }
        text(panel.x+panel.w-108,panel.y+20,"TAB / ESC CLOSE",1,Muted);
        std::string note="CLICK OR PRESS A NUMBER TO BUILD.  Q SHOWS "+std::string(state.page==0?"GUNS":"GEAR");
        const auto count=[](double v) { return std::to_string(static_cast<int>(v+1.0e-6)); };
        for(std::size_t i=0;i<CarriedCount;++i) {
            const auto card=layout.item(i);
            const auto item=static_cast<Item>(i);
            const double have=player.amount(item);
            const bool owned=have>=1.0, hover=card.contains(cursor);
            rect(card.x,card.y,card.w,card.h,hover?glm::vec4(0.20F,0.07F,0.07F,1):glm::vec4(0.09F,0.07F,0.08F,1));
            icon(card.x+8,card.y+8,4,item,owned?1.0F:0.32F);
            const std::string amount=count(have), limit="/"+count(info(item).limit);
            text(card.x+card.w-6-static_cast<float>(amount.size())*12,card.y+10,amount,2,owned?Ink:Muted);
            text(card.x+card.w-6-static_cast<float>(limit.size())*6,card.y+30,limit,1,Muted);
            text(card.x+8,card.y+48,info(item).name,1,owned?Ink:Muted);
            rect(card.x,card.y+card.h-2,card.w*static_cast<float>(std::clamp(have/info(item).limit,0.0,1.0)),2,Accent);
            if(hover) note=std::string(info(item).name)+": "+std::string(info(item).note);
        }
        for(std::size_t i=0;i<InventoryLayout::rows(state.page);++i) {
            const auto row=layout.recipe(i);
            const auto& recipe=Recipes[InventoryLayout::first(state.page)+i];
            const bool ready=player.canCraft(recipe), hover=row.contains(cursor), full=player.amount(recipe.result)+1.0>info(recipe.result).limit;
            rect(row.x,row.y,row.w,row.h,hover?glm::vec4(0.24F,0.07F,0.06F,1):glm::vec4(0.09F,0.07F,0.08F,1));
            if(ready) rect(row.x,row.y,3,row.h,Accent);
            text(row.x+9,row.y+17,std::to_string(i+1),1,Muted);
            icon(row.x+22,row.y+8,3,recipe.result,ready||full?1.0F:0.45F);
            text(row.x+56,row.y+7,info(recipe.result).name,1.5F,ready||full?Ink:Muted);
            float x=row.x+56;
            if(full) text(x,row.y+26,state.page==1?"OWNED":"MAXIMUM REACHED",1,Muted);
            else for(const auto& need:recipe.needs) if(need.amount>0.0) {
                const std::string part=count(need.amount)+" "+std::string(info(need.item).name);
                text(x,row.y+26,part,1,player.amount(need.item)>=need.amount?Ink:Accent);
                x+=static_cast<float>(part.size())*6+7;
            }
            if(hover) note=std::string(info(recipe.result).name)+": "+std::string(info(recipe.result).note);
        }
        text(panel.x+12,panel.y+panel.h-24,note,1.5F,Muted);
    }
    void hud(const Player& player,int width,int height,const HudState& state,glm::vec2 cross) {
        ui.clear();
        // One UI unit is one window pixel: fractional scaling drops bitmap font rows.
        const float w=static_cast<float>(width),h=static_cast<float>(height);
        rect(20,20,278,70,Panel); rect(20,20,3,70,Accent);
        text(36,32,"ASHFALL",3,Ink); text(37,61,"A WORLD WORTH LEAVING BEHIND",1,Muted);
        char buffer[256];
        std::snprintf(buffer,sizeof(buffer),"%.0F FPS  /  %.1F MS",state.fps,state.frameMs);
        const float fpsWidth=static_cast<float>(std::string_view(buffer).size())*12+26;
        rect(w-20-fpsWidth,20,fpsWidth,44,Panel); text(w-6-fpsWidth,34,buffer,2,state.fps>=58?Ink:Accent);
        if(state.help && !state.paused) {
            rect(20,106,284,182,Panel);
            text(34,120,"FIELD GUIDE",2,Accent);
            text(34,147,"WASD MOVE  /  MOUSE LOOK",1.5F);
            text(34,165,"SPACE JUMP  /  SHIFT SPRINT",1.5F);
            text(34,183,"LMB DIG, HIT  /  RMB TOOL",1.5F);
            text(34,201,"E SEARCH  /  TAB INVENTORY",1.5F);
            text(34,219,"Q GUNS OR TOOLS  /  F PUNCH",1.5F);
            text(34,237,"1-5 PICK  /  [ ] BRUSH SIZE",1.5F);
            text(34,255,"V VIEW  /  F1 HIDE GUIDE",1.5F);
        }
        if(state.debug) {
            rect(20,state.help?302:106,370,103,Panel);
            const float y=state.help?314.0F:118.0F;
            std::snprintf(buffer,sizeof(buffer),"XYZ %.1F %.1F %.1F",player.state().x,player.state().y,player.state().z);
            text(32,y,buffer,1.5F);
            std::snprintf(buffer,sizeof(buffer),"CHUNKS %zu  JOBS %zu  EDITS %zu",state.world.resident,state.world.pending,state.world.dirtyEdits);
            text(32,y+20,buffer,1.5F);
            std::snprintf(buffer,sizeof(buffer),"DRAWS %zu  TRI %zu  GPU %.1F MB",statistics.drawCalls,statistics.triangles,statistics.meshBytes/1048576.0);
            text(32,y+40,buffer,1.5F);
            std::snprintf(buffer,sizeof(buffer),"GEN %.2F MS  MESH %.2F MS",state.world.lastGenerationMs,state.world.lastMeshMs);
            text(32,y+60,buffer,1.5F);
        }
        static constexpr std::array<std::string_view, ToolCount> Tools = {"RAISE", "FLATTEN", "BEACON", "CHARGE", "MEDKIT", "REVOLVER", "SHOTGUN", "NAILGUN", "RAILGUN", "ROCKETS"};
        const float slot=118,gap=5,total=BuildToolCount*slot+(BuildToolCount-1)*gap,left=(w-total)/2,top=h-67;
        rect(left-10,top-8,total+20,56,Panel);
        const auto gauge=[&](float y,double value,double most,glm::vec4 color,const std::string& label) {
            rect(left-10,y,total+20,20,Panel);
            rect(left-8,y+2,(total+16)*static_cast<float>(std::clamp(value/most,0.0,1.0)),16,color);
            text(left-2,y+3,label,2,Ink);
        };
        const auto whole=[](double value) { return std::to_string(static_cast<int>(std::ceil(value))); };
        const auto stored=[](double value) { return std::to_string(static_cast<int>(value+1.0e-6)); };
        const double health=player.state().health;
        gauge(top-52,player.amount(Item::Soil),SoilCapacity,{0.46F,0.25F,0.17F,1},"SOIL "+stored(player.amount(Item::Soil)));
        gauge(top-30,health,Player::MaxHealth,health>30?glm::vec4(0.78F,0.06F,0.05F,1):Accent,"HP "+whole(health));
        const std::string ore="IRON "+stored(player.amount(Item::Iron))+" CRYSTAL "+stored(player.amount(Item::Crystal))+" SCRAP "+stored(player.amount(Item::Scrap))+" PARTS "+stored(player.amount(Item::Electronics));
        text(left+total+2-static_cast<float>(ore.size())*12,top-49,ore,2,Ink);
        const bool armed=isGun(static_cast<Tool>(player.state().selected));
        const int group=armed?BuildToolCount:0; // the bar shows either tools or guns
        for(int i=group;i<group+BuildToolCount;++i) {
            const float x=left+(i-group)*(slot+gap);
            const bool selected=i==player.state().selected;
            rect(x,top,slot,40,selected?glm::vec4(0.30F,0.06F,0.05F,1):glm::vec4(0.09F,0.07F,0.08F,1));
            if(selected) { rect(x,top+37,slot,3,Accent); rect(x,top,slot,2,Accent); }
            text(x+6,top+6,std::to_string(i-group+1),1,Muted);
            const auto tool=static_cast<Tool>(i);
            if(armed) {
                const bool owned=player.amount(gunItem(tool))>=1.0;
                const float ready=state.ready[static_cast<std::size_t>(i-group)];
                const double iron=gunInfo(tool).iron;
                centered(x+slot/2,top+9,Tools[static_cast<std::size_t>(i)],2,!owned?glm::vec4(0.34F,0.30F,0.31F,1):selected?Ink:Muted);
                const std::string detail=!owned?"NOT BUILT":tool==Tool::Revolver?"COINS "+std::to_string(state.coins):tool==Tool::Railgun?(ready<1.0F?"CHARGING":"CHARGED"):"X"+stored(player.amount(Item::Iron)/iron);
                centered(x+slot/2,top+26,detail,1,owned&&(iron<=0.0||player.amount(Item::Iron)>=iron)?Ink:Muted);
                if(owned && ready<1.0F) rect(x,top+37,slot*ready,3,Ink);
                continue;
            }
            const bool counted=tool==Tool::Beacon||tool==Tool::Charge||tool==Tool::Medkit;
            centered(x+slot/2,top+(counted?9:14),Tools[static_cast<std::size_t>(i)],2,selected?Ink:Muted);
            if(counted) {
                const double count=player.amount(tool==Tool::Beacon?Item::Beacon:tool==Tool::Charge?Item::Charge:Item::Medkit);
                centered(x+slot/2,top+26,"X"+stored(count),1,count>=1?Ink:Muted);
            }
        }
        const float hintY=w>=1190?h-22:h-136; // clear of the hotbar in narrow windows
        text(20,hintY,armed?"Q TOOLS / F PUNCH / E SEARCH / TAB INVENTORY":"Q GUNS / F PUNCH / E SEARCH / TAB INVENTORY",1,Ink);
        const std::string right="F5 SAVE  /  F9 RELOAD  /  ESC PAUSE";
        text(w-static_cast<float>(right.size())*6-20,hintY,right,1,Ink);
        if(!state.paused && !state.inventory && !player.dead()) {
            if(!state.prompt.empty()) {
                const float length=static_cast<float>(state.prompt.size())*9+20;
                rect((w-length)/2,h-212,length,26,Panel); centered(w/2,h-204,state.prompt,1.5F);
            }
            rect(cross.x-6,cross.y,4,1,Ink); rect(cross.x+3,cross.y,4,1,Ink);
            rect(cross.x,cross.y-6,1,4,Ink); rect(cross.x,cross.y+3,1,4,Ink);
            if(!state.enemy.empty()) {
                centered(cross.x,cross.y+26,state.enemy,1.5F,Accent);
                rect(cross.x-42,cross.y+45,84,4,Panel); rect(cross.x-42,cross.y+45,84*state.enemyHealth,4,Accent);
            } else if(state.target) {
                centered(cross.x,cross.y+26,info(state.target->material).name,1.5F);
            }
        }
        if(!state.message.empty()) {
            const float length=std::min(static_cast<float>(state.message.size())*9.0F,w-60);
            rect((w-length)/2-12,h-176,length+24,29,Panel);
            centered(w/2,h-167,state.message,1.5F,Accent);
        }
        if(state.inventory && !state.paused) inventory(player,{width,height},state);
        if(player.hurtFlash()>0) rect(0,0,w,h,glm::vec4(0.75F,0.0F,0.0F,0.38F*player.hurtFlash()));
        if(player.dead() && !state.paused) {
            rect(0,0,w,h,glm::vec4(0.16F,0.0F,0.0F,0.72F));
            centered(w/2,h/2-50,"YOU ARE DEAD",5,Accent);
            centered(w/2,h/2+14,"SPACE   RISE AGAIN",2);
            centered(w/2,h/2+44,"YOU KEEP WHAT YOU CARRIED",1.5F,Muted);
        }
        if(state.paused) {
            rect(0,0,w,h,glm::vec4(0.05F,0.0F,0.005F,0.66F));
            rect(w/2-265,h/2-167,530,318,Panel);
            centered(w/2,h/2-139,"TAKE SHELTER",3,Accent);
            centered(w/2,h/2-96,"WORLD PAUSED",1.5F,Muted);
            centered(w/2,h/2-57,"ESC / CLICK   RETURN TO WORLD",2);
            centered(w/2,h/2-24,"F5   SAVE PROGRESS",2);
            centered(w/2,h/2+9,"F9   RELOAD LAST CHECKPOINT",2);
            centered(w/2,h/2+42,"F3   PERFORMANCE DETAILS",2);
            centered(w/2,h/2+75,"Q   SAVE AND QUIT",2);
            centered(w/2,h/2+(state.credit.empty()?116:106),"SHAPE SOMETHING THAT OUTLASTS YOU.",1.5F,Muted);
            centered(w/2,h/2+130,state.credit,1.5F,Muted);
        }
        glUseProgram(uiProgram); glUniform2f(uiSizeLocation,w,h);
        glBindVertexArray(uiVao); glBindBuffer(GL_ARRAY_BUFFER,uiVbo);
        glBufferData(GL_ARRAY_BUFFER,static_cast<GLsizeiptr>(ui.size()*sizeof(UiVertexData)),ui.data(),GL_STREAM_DRAW);
        glDrawArrays(GL_TRIANGLES,0,static_cast<GLsizei>(ui.size()));
    }
};

Renderer::Renderer(const Terrain& terrain) : impl_(std::make_unique<Impl>(terrain)) { impl_->initialize(); }
void Renderer::setCharacter(const CharacterModel& model) { impl_->loadCharacter(model); }
void Renderer::setTerrain(const Terrain& terrain) { impl_->terrain=terrain; impl_->farBuilt=false; }
Renderer::~Renderer() = default;
void Renderer::sync(std::vector<MeshUpdate> updates,std::span<const ChunkPos> resident) {
    std::unordered_set<ChunkPos,ChunkHash> keep(resident.begin(),resident.end());
    if(std::erase_if(impl_->meshes,[&](const auto& pair){return !keep.contains(pair.first);})) impl_->farHoles=true;
    std::vector<ModelVertex> props;
    for(auto& update:updates) if(keep.contains(update.pos)) {
        props.clear();
        ModelBuilder builder{props};
        for(const auto& prop:update.props) builder.prop(prop);
        const auto [mesh,added]=impl_->meshes.try_emplace(update.pos);
        mesh->second.upload(update.mesh,props);
        impl_->farHoles|=added;
    }
}
void Renderer::draw(const Player& player,int width,int height,const RenderStyle& style,const HudState& hud,const Creatures* creatures,const CharacterView* character) {
    if(width<=0||height<=0) return;
    auto& r=*impl_;
    r.resize(std::max(1,static_cast<int>(width*style.scale)),std::max(1,static_cast<int>(height*style.scale)));
    const double cycle=player.state().dayTime*6.283185307179586;
    const float daylight=0.54F+0.46F*static_cast<float>(std::clamp(std::sin(cycle),0.0,1.0));
    const float noon=(daylight-0.54F)/0.46F;
    const glm::vec3 horizon=glm::mix(glm::vec3(0.21F,0.045F,0.085F),glm::vec3(0.88F,0.36F,0.17F),noon);
    const glm::vec3 zenith=glm::mix(glm::vec3(0.025F,0.012F,0.040F),glm::vec3(0.27F,0.045F,0.060F),noon);
    const glm::vec3 sun=glm::normalize(glm::vec3(std::cos(cycle),std::sin(cycle),-0.35));
    glBindFramebuffer(GL_FRAMEBUFFER,r.framebuffer); glViewport(0,0,r.sceneWidth,r.sceneHeight);
    glClearColor(horizon.r,horizon.g,horizon.b,1); glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST); glEnable(GL_CULL_FACE); glDisable(GL_BLEND);
    glDepthFunc(GL_LEQUAL); glCullFace(GL_BACK); glFrontFace(GL_CCW);
    const auto eye=character?character->camera:player.eye();
    const glm::dvec3 worldOrigin{std::floor(eye.x/ChunkSize)*ChunkSize,0,std::floor(eye.z/ChunkSize)*ChunkSize};
    const glm::vec3 localEye=glm::vec3(eye-worldOrigin);
    constexpr float FarPlane=360.0F;
    r.updateFar({floorDiv(static_cast<int>(std::floor(eye.x)),ChunkSize),floorDiv(static_cast<int>(std::floor(eye.z)),ChunkSize)});
    const auto projection=glm::perspective(glm::radians(72.0F/std::max(1.0F,hud.zoom)),static_cast<float>(width)/height,0.08F,FarPlane);
    const auto view=glm::lookAt(localEye,localEye+glm::vec3(player.direction()),glm::vec3(0,1,0));
    const auto vp=projection*view;
    const auto frustum=planes(vp);
    std::array<glm::vec4,4> lamps{};
    {
        auto beacons=player.state().beacons;
        const auto nearer=[&](glm::dvec3 a,glm::dvec3 b){return glm::length(a-eye)<glm::length(b-eye);};
        std::sort(beacons.begin(),beacons.end(),nearer);
        for(std::size_t i=0;i<std::min(beacons.size(),lamps.size());++i)
            lamps[i]=glm::vec4(glm::vec3(beacons[i]+glm::dvec3(0,1.5,0)-worldOrigin),15.0F);
    }
    // The key light follows the sun but never drops low enough to leave the ground unlit.
    const glm::vec3 key=glm::normalize(glm::vec3(sun.x*0.8F,std::max(sun.y,0.0F)*0.7F+0.45F,-0.35F));
    for(const auto& [id,at]:{std::pair{r.modelProgram,r.modelLocations},std::pair{r.characterProgram,r.characterLocations},std::pair{r.terrainProgram,r.terrainLocations}}) {
        glUseProgram(id);
        glUniformMatrix4fv(at.vp,1,GL_FALSE,glm::value_ptr(vp));
        glUniform3fv(at.eye,1,glm::value_ptr(localEye));
        glUniform2f(at.snap,r.sceneWidth*0.5F,r.sceneHeight*0.5F); // whole scene pixels
        glUniform4fv(at.lamps,4,glm::value_ptr(lamps[0]));
        glUniform3fv(at.horizon,1,glm::value_ptr(horizon)); glUniform3fv(at.zenith,1,glm::value_ptr(zenith));
        glUniform1f(at.day,daylight);
        glUniform2f(at.range,50.0F,310.0F);
        glUniform3fv(at.key,1,glm::value_ptr(key));
    }
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D_ARRAY,r.tiles);
    r.statistics={};
    // Front-to-back column order encourages early depth rejection on older GPUs.
    struct Draw { ChunkPos pos; GpuMesh* mesh; float distance; };
    std::vector<Draw> draws; draws.reserve(r.meshes.size());
    for(auto& [pos,mesh]:r.meshes) {
        r.statistics.meshBytes+=mesh.bytes;
        const glm::vec3 offset=glm::vec3(glm::dvec3(pos.x*ChunkSize,0,pos.z*ChunkSize)-worldOrigin);
        if((mesh.count||mesh.propCount) && visible(frustum,offset-glm::vec3(2,0,2),offset+glm::vec3(ChunkSize+2,WorldHeight,ChunkSize+2))) {
            const auto delta=offset+glm::vec3(8,0,8)-glm::vec3(localEye.x,0,localEye.z);
            draws.push_back({pos,&mesh,glm::dot(delta,delta)});
        }
    }
    std::sort(draws.begin(),draws.end(),[](const Draw& a,const Draw& b){return a.distance<b.distance;});
    for(const auto& draw:draws) {
        const glm::vec3 offset=glm::vec3(glm::dvec3(draw.pos.x*ChunkSize,0,draw.pos.z*ChunkSize)-worldOrigin);
        glUniform3fv(r.terrainLocations.offset,1,glm::value_ptr(offset)); glBindVertexArray(draw.mesh->vao);
        glDrawElements(GL_TRIANGLES,draw.mesh->count,GL_UNSIGNED_INT,nullptr);
        ++r.statistics.drawCalls; r.statistics.triangles+=static_cast<std::size_t>(draw.mesh->count)/3;
    }
    if(r.farCount>0) {
        const glm::vec3 offset=glm::vec3(glm::dvec3((r.farCenter.x-Impl::FarReach)*ChunkSize,0,(r.farCenter.z-Impl::FarReach)*ChunkSize)-worldOrigin);
        glUniform3fv(r.terrainLocations.offset,1,glm::value_ptr(offset)); glBindVertexArray(r.farVao);
        glDrawElements(GL_TRIANGLES,r.farCount,GL_UNSIGNED_INT,nullptr);
        ++r.statistics.drawCalls; r.statistics.triangles+=static_cast<std::size_t>(r.farCount)/3;
    }
    glUseProgram(r.modelProgram);
    for(const auto& draw:draws) if(draw.mesh->propCount) {
        const glm::vec3 offset=glm::vec3(glm::dvec3(draw.pos.x*ChunkSize,0,draw.pos.z*ChunkSize)-worldOrigin);
        glUniform3fv(r.modelLocations.offset,1,glm::value_ptr(offset)); glBindVertexArray(draw.mesh->propVao);
        glDrawArrays(GL_TRIANGLES,0,draw.mesh->propCount);
        ++r.statistics.drawCalls; r.statistics.triangles+=static_cast<std::size_t>(draw.mesh->propCount)/3;
    }
    if(r.skylineCount>0) {
        const glm::vec3 offset=glm::vec3(glm::dvec3((r.farCenter.x-Impl::FarReach)*ChunkSize,0,(r.farCenter.z-Impl::FarReach)*ChunkSize)-worldOrigin);
        glUniform3fv(r.modelLocations.offset,1,glm::value_ptr(offset)); glBindVertexArray(r.skylineVao);
        glDrawArrays(GL_TRIANGLES,0,r.skylineCount);
        ++r.statistics.drawCalls; r.statistics.triangles+=static_cast<std::size_t>(r.skylineCount)/3;
    }
    r.buildModels(creatures,player,worldOrigin);
    const auto held=static_cast<Tool>(player.state().selected);
    const float ready=isGun(held)?hud.ready[static_cast<std::size_t>(player.state().selected-BuildToolCount)]:1.0F;
    const bool shown=character && character->visible && r.characterCount>0;
    const glm::vec3 feet(player.feet()-worldOrigin);
    if(shown && !player.dead()) {
        ModelBuilder builder{r.models};
        builder.exposure=character->exposure;
        const auto hand=glm::translate(glm::mat4(1.0F),feet)*character->pose.tool;
        if(isGun(held)) builder.gun(hand,held,hud.recoil,hud.flash,ready,hud.time);
        else builder.tool(hand,hud.working,hud.time);
    }
    r.drawModels(glm::vec3(0.0F));
    if(shown) r.drawCharacter(*character,feet);
    // Sky last: terrain depth rejects hidden pixels before the costlier noise runs.
    const auto inverseView=glm::inverse(projection*glm::mat4(glm::mat3(view)));
    glUseProgram(r.skyProgram); glBindVertexArray(r.screenVao);
    glUniformMatrix4fv(r.skyInverseLocation,1,GL_FALSE,glm::value_ptr(inverseView));
    glUniform3fv(r.skySunLocation,1,glm::value_ptr(sun));
    glUniform3fv(r.skyHorizonLocation,1,glm::value_ptr(horizon)); glUniform3fv(r.skyZenithLocation,1,glm::value_ptr(zenith));
    glDrawArrays(GL_TRIANGLES,0,3);
    if(hud.target && !hud.paused && !player.dead()) r.ring(*hud.target,hud.brush,worldOrigin,vp);
    if(!character && !player.dead() && hud.zoom<=1.5F) { // the held tool draws over everything, so it never clips into walls
        glClear(GL_DEPTH_BUFFER_BIT);
        const double stride=player.walked()*2.1,time=static_cast<double>(hud.time);
        const glm::vec3 sway(std::sin(stride)*0.012,-std::abs(std::cos(stride))*0.012+(hud.working?std::sin(time*55.0)*0.004:0.0),0.0);
        const auto hand=glm::translate(glm::inverse(view),glm::vec3(0.30F,-0.24F,isGun(held)?-0.68F:-0.62F)+sway);
        r.models.clear();
        ModelBuilder builder{r.models};
        builder.exposure=0.8F;
        if(isGun(held)) builder.gun(hand,held,hud.recoil,hud.flash,ready,time);
        else builder.tool(hand,hud.working,time);
        glUseProgram(r.modelProgram); r.drawModels(glm::vec3(0.0F));
    }
    glBindFramebuffer(GL_FRAMEBUFFER,0); glViewport(0,0,width,height);
    glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
    glUseProgram(r.postProgram); glBindVertexArray(r.screenVao); glBindTexture(GL_TEXTURE_2D,r.colorTexture);
    glUniform1f(r.postLevelsLocation,static_cast<float>(style.colorLevels)); glUniform1i(r.postDitherLocation,style.dither);
    glDrawArrays(GL_TRIANGLES,0,3);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
    // From behind, the player's own line of sight meets the ground away from the screen center.
    glm::vec2 cross(static_cast<float>(width)*0.5F,static_cast<float>(height)*0.5F);
    if(character) {
        const glm::vec4 clip=vp*glm::vec4(glm::vec3(character->aim-worldOrigin),1.0F);
        if(clip.w>0.1F) cross=glm::round(glm::vec2(clip.x/clip.w+1.0F,1.0F-clip.y/clip.w)*cross);
    }
    r.hud(player,width,height,hud,cross);
    glBindVertexArray(0);
}
RenderStats Renderer::stats() const { return impl_->statistics; }
} // namespace ashfall
