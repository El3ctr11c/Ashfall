#include "ashfall/renderer.hpp"
#include <GL/glew.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <array>
#include <cmath>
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

constexpr const char* WorldVertex = R"GLSL(#version 140
in vec4 aPosition;
in vec4 aDetail;
uniform mat4 uViewProjection;
uniform vec3 uOffset;
uniform vec3 uEye;
out vec3 vTexture;
out float vShade;
out vec3 vRelative;
void main() {
    vec3 p = aPosition.xyz;
    float axis = floor(aDetail.x * 0.5);
    vec2 uv = axis < 0.5 ? p.zy : (axis < 1.5 ? p.xz : p.xy);
    vTexture = vec3(uv, aPosition.w);
    vShade = aDetail.y / 255.0;
    vec3 relative = p + uOffset;
    vRelative = relative - uEye;
    gl_Position = uViewProjection * vec4(relative, 1.0);
}
)GLSL";
// Shared by the sky and terrain fog, so distant terrain dissolves into the sky behind it.
#define ASHFALL_SKY_GRADIENT R"GLSL(
uniform vec3 uHorizon;
uniform vec3 uZenith;
vec3 skyGradient(vec3 direction) {
    float up = clamp(direction.y, 0.0, 1.0);
    return mix(uHorizon, uZenith, 1.0 - pow(1.0 - up, 3.5));
}
)GLSL"
constexpr const char* WorldFragment = "#version 140\n" ASHFALL_SKY_GRADIENT R"GLSL(
uniform sampler2DArray uTiles;
uniform float uDaylight;
uniform vec2 uFogRange;
in vec3 vTexture;
in float vShade;
in vec3 vRelative;
out vec4 color;
void main() {
    vec3 albedo = texture(uTiles, vTexture).rgb;
    // Face shades span roughly 0.52-1.0. Stretch them into a hard split between
    // a warm key light and cold shadow instead of an even grey falloff.
    float key = smoothstep(0.50, 1.0, vShade);
    vec3 light = mix(vec3(0.36, 0.33, 0.46), vec3(1.16, 1.02, 0.90), key);
    float distance = length(vRelative);
    float fog = smoothstep(uFogRange.x, uFogRange.y, distance);
    color = vec4(mix(albedo * light * uDaylight, skyGradient(vRelative / max(distance, 0.001)), fog), 1.0);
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
// Creatures and debris: flat-shaded color, with vertices snapped to a coarse screen
// grid for the unstable PS1 look. Safe here because these meshes are closed.
constexpr const char* ModelVertexShader = R"GLSL(#version 140
in vec3 aPosition;
in vec4 aDetail; // color, then shade; negative shade marks a glowing surface
uniform mat4 uViewProjection;
uniform vec3 uEye;
uniform vec2 uSnap;
out vec3 vColor;
out vec3 vRelative;
flat out float vShade;
void main() {
    vColor = aDetail.rgb;
    vShade = aDetail.a;
    vRelative = aPosition - uEye;
    vec4 clip = uViewProjection * vec4(aPosition, 1.0);
    if (clip.w > 0.2) clip.xy = floor(clip.xy / clip.w * uSnap + 0.5) / uSnap * clip.w;
    gl_Position = clip;
}
)GLSL";
constexpr const char* ModelFragment = "#version 140\n" ASHFALL_SKY_GRADIENT R"GLSL(
uniform float uDaylight;
uniform vec2 uFogRange;
in vec3 vColor;
in vec3 vRelative;
flat in float vShade;
out vec4 color;
void main() {
    vec3 light = mix(vec3(0.36, 0.33, 0.46), vec3(1.16, 1.02, 0.90), clamp(vShade, 0.0, 1.0)) * uDaylight;
    float distance = length(vRelative);
    float fog = smoothstep(uFogRange.x, uFogRange.y, distance);
    vec3 lit = vShade < 0.0 ? vColor : vColor * light;
    color = vec4(mix(lit, skyGradient(vRelative / max(distance, 0.001)), fog), 1.0);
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

struct GpuMesh {
    GLuint vao{}, vbo{}, ebo{};
    GLsizei count{};
    std::size_t bytes{};
    GpuMesh() = default;
    GpuMesh(const GpuMesh&) = delete;
    GpuMesh& operator=(const GpuMesh&) = delete;
    ~GpuMesh() {
        glDeleteBuffers(1, &vbo); glDeleteBuffers(1, &ebo); glDeleteVertexArrays(1, &vao);
    }
    void upload(const Mesh& mesh) {
        if (mesh.indices.size() > static_cast<std::size_t>(std::numeric_limits<GLsizei>::max()))
            throw std::runtime_error("Chunk mesh exceeds draw limit");
        if (!vao) {
            glGenVertexArrays(1, &vao); glGenBuffers(1, &vbo); glGenBuffers(1, &ebo);
        }
        count = static_cast<GLsizei>(mesh.indices.size());
        bytes = mesh.vertices.size() * sizeof(Vertex) + mesh.indices.size() * sizeof(std::uint32_t);
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.vertices.size() * sizeof(Vertex)), mesh.vertices.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.indices.size() * sizeof(std::uint32_t)), mesh.indices.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0); glEnableVertexAttribArray(1);
        glVertexAttribPointer(0, 4, GL_UNSIGNED_BYTE, GL_FALSE, sizeof(Vertex), nullptr);
        glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(4));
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
    case '%': return {17,2,4,4,8,16,17}; case '=': return {0,0,31,0,31,0,0};
    default: return {};
    }
}
// Grimy 16x16 tiles: blotches at a coarse scale plus grain, crushed to a few
// tones per material so they stay readable after colour reduction.
std::vector<std::uint8_t> tilePixels() {
    constexpr int Size = 16, Cell = 4;
    std::vector<std::uint8_t> pixels(Size * Size * BlockCount * 3);
    const auto random = [](int x, int y, std::size_t material) {
        auto h = static_cast<std::uint32_t>(x) * 0x9e3779b9U ^ static_cast<std::uint32_t>(y) * 0x85ebca6bU ^
                 static_cast<std::uint32_t>(material) * 0xc2b2ae35U;
        h ^= h >> 15U; h *= 0x2c1b3c6dU; h ^= h >> 12U; h *= 0x297a2d39U; h ^= h >> 15U;
        return static_cast<float>(h & 0xffffU) / 65535.0F;
    };
    for (std::size_t material = 0; material < BlockCount; ++material) {
        const auto block = static_cast<Block>(material);
        // Lattice coordinates wrap, keeping repeated tiles seamless.
        const auto blotch = [&](int x, int y) {
            constexpr int Cells = Size / Cell;
            const int cx = x / Cell, cy = y / Cell;
            const float tx = static_cast<float>(x % Cell) / Cell, ty = static_cast<float>(y % Cell) / Cell;
            const auto at = [&](int i, int j) { return random(i % Cells + 100, j % Cells + 100, material); };
            return glm::mix(glm::mix(at(cx, cy), at(cx + 1, cy), tx),
                            glm::mix(at(cx, cy + 1), at(cx + 1, cy + 1), tx), ty);
        };
        for (int y = 0; y < Size; ++y) for (int x = 0; x < Size; ++x) {
            const float grain = random(x, y, material);
            float light = std::floor((blotch(x, y) * 0.65F + grain * 0.35F) * 5.0F) / 4.0F;
            light = 0.66F + light * 0.48F;
            switch (block) {
            case Block::Stone: // offset slabs with chipped seams
                if (y % 8 == 0 || (x + (y / 8) * 7) % 16 == 0) light *= grain > 0.2F ? 0.50F : 0.8F;
                else if (y % 8 == 1) light *= 1.14F;
                break;
            case Block::Planks:
                if (y % 8 == 0 || (x + (y / 8) * 8) % 16 == 0) light *= 0.42F;
                else if (y % 8 == 4 && (x + (y / 8) * 8) % 16 == 2) light *= 0.35F; // nail
                break;
            case Block::Log: if (x % 4 == 0) light *= 0.48F; break;
            case Block::Leaves: if (grain < 0.28F) light *= 0.38F; break;
            case Block::Ore: light *= blotch(x, y) > 0.52F ? 1.45F : 0.42F; break;
            case Block::Glass:
                light = (x == 0 || y == 0) ? 0.35F : (x == y || x == y + 1 ? 1.30F : 0.80F);
                break;
            default: break;
            }
            for (std::size_t c = 0; c < 3; ++c) {
                const auto index = ((material * Size + static_cast<std::size_t>(y)) * Size + static_cast<std::size_t>(x)) * 3 + c;
                pixels[index] = static_cast<std::uint8_t>(std::clamp(Blocks[material].color[c] * light, 0.0F, 255.0F));
            }
        }
    }
    return pixels;
}
struct ModelVertex { glm::vec3 position; glm::vec3 color; float shade; };
// Placeholder creatures are assembled from tapered boxes until authored models exist.
struct ModelBuilder {
    std::vector<ModelVertex>& out;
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
            glm::vec3 normal = glm::cross(c - a, d - b);
            const float length = glm::length(normal);
            if (length < 1.0e-9F) continue;
            normal /= length;
            const bool outward = glm::dot(normal, (a + b + c + d) * 0.25F - center) >= 0.0F;
            if (!outward) normal = -normal;
            const float shade = glow ? -1.0F : std::clamp(0.45F + 0.60F * glm::dot(normal, glm::vec3(0.37F, 0.89F, 0.26F)), 0.0F, 1.0F);
            const std::array<glm::vec3, 6> order = outward ? std::array<glm::vec3, 6>{a, b, c, a, c, d}
                                                           : std::array<glm::vec3, 6>{a, c, b, a, d, c};
            for (const auto& p : order) out.push_back({p, color, shade});
        }
    }
    void creature(const Creature& c, glm::vec3 base) {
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
    GLint vpLocation{}, offsetLocation{}, eyeLocation{}, horizonLocation{}, zenithLocation{}, dayLocation{}, rangeLocation{};
    GLint skyInverseLocation{}, skySunLocation{}, skyHorizonLocation{}, skyZenithLocation{};
    GLint modelVpLocation{}, modelEyeLocation{}, modelSnapLocation{}, modelDayLocation{}, modelRangeLocation{};
    GLint modelHorizonLocation{}, modelZenithLocation{};
    GLint postLevelsLocation{}, postDitherLocation{};
    GLint uiSizeLocation{}, lineVpLocation{};
    std::unordered_map<ChunkPos, GpuMesh, ChunkHash> meshes;
    std::vector<UiVertexData> ui;
    std::vector<ModelVertex> models;
    RenderStats statistics;

    ~Impl() {
        glDeleteProgram(terrainProgram); glDeleteProgram(uiProgram); glDeleteProgram(lineProgram);
        glDeleteProgram(modelProgram); glDeleteBuffers(1,&modelVbo); glDeleteVertexArrays(1,&modelVao);
        glDeleteProgram(skyProgram); glDeleteProgram(postProgram); glDeleteVertexArrays(1,&screenVao);
        glDeleteTextures(1,&tiles); glDeleteTextures(1,&colorTexture);
        glDeleteRenderbuffers(1,&depthBuffer); glDeleteFramebuffers(1,&framebuffer);
        glDeleteBuffers(1,&uiVbo); glDeleteBuffers(1,&lineVbo);
        glDeleteVertexArrays(1,&uiVao); glDeleteVertexArrays(1,&lineVao);
    }
    void initialize() {
        terrainProgram = program(WorldVertex, WorldFragment);
        modelProgram = program(ModelVertexShader, ModelFragment);
        modelVpLocation = glGetUniformLocation(modelProgram,"uViewProjection");
        modelEyeLocation = glGetUniformLocation(modelProgram,"uEye");
        modelSnapLocation = glGetUniformLocation(modelProgram,"uSnap");
        modelDayLocation = glGetUniformLocation(modelProgram,"uDaylight");
        modelRangeLocation = glGetUniformLocation(modelProgram,"uFogRange");
        modelHorizonLocation = glGetUniformLocation(modelProgram,"uHorizon");
        modelZenithLocation = glGetUniformLocation(modelProgram,"uZenith");
        skyProgram = program(ScreenVertex, SkyFragment);
        postProgram = program(ScreenVertex, PostFragment);
        uiProgram = program(UiVertex, UiFragment);
        lineProgram = program(LineVertex, LineFragment);
        vpLocation = glGetUniformLocation(terrainProgram,"uViewProjection");
        offsetLocation = glGetUniformLocation(terrainProgram,"uOffset");
        eyeLocation = glGetUniformLocation(terrainProgram,"uEye");
        horizonLocation = glGetUniformLocation(terrainProgram,"uHorizon");
        zenithLocation = glGetUniformLocation(terrainProgram,"uZenith");
        skyInverseLocation = glGetUniformLocation(skyProgram,"uInverseView");
        skySunLocation = glGetUniformLocation(skyProgram,"uSun");
        skyHorizonLocation = glGetUniformLocation(skyProgram,"uHorizon");
        skyZenithLocation = glGetUniformLocation(skyProgram,"uZenith");
        postLevelsLocation = glGetUniformLocation(postProgram,"uLevels");
        postDitherLocation = glGetUniformLocation(postProgram,"uDither");
        glUseProgram(postProgram);
        glUniform1i(glGetUniformLocation(postProgram,"uScene"),0);
        dayLocation = glGetUniformLocation(terrainProgram,"uDaylight");
        rangeLocation = glGetUniformLocation(terrainProgram,"uFogRange");
        uiSizeLocation = glGetUniformLocation(uiProgram,"uSize");
        lineVpLocation = glGetUniformLocation(lineProgram,"uViewProjection");
        glUseProgram(terrainProgram);
        glUniform1i(glGetUniformLocation(terrainProgram,"uTiles"),0);
        const auto pixels = tilePixels();
        glGenTextures(1,&tiles); glBindTexture(GL_TEXTURE_2D_ARRAY,tiles);
        glPixelStorei(GL_UNPACK_ALIGNMENT,1);
        glTexImage3D(GL_TEXTURE_2D_ARRAY,0,GL_RGB8,16,16,static_cast<GLsizei>(BlockCount),0,GL_RGB,GL_UNSIGNED_BYTE,pixels.data());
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
        glEnableVertexAttribArray(0); glEnableVertexAttribArray(1);
        glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,sizeof(ModelVertex),nullptr);
        glVertexAttribPointer(1,4,GL_FLOAT,GL_FALSE,sizeof(ModelVertex),reinterpret_cast<void*>(3*sizeof(float)));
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
        glRenderbufferStorage(GL_RENDERBUFFER,GL_DEPTH_COMPONENT16,w,h);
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
    void outline(const RayHit& target, glm::vec3 origin, const glm::mat4& vp) {
        const glm::vec3 lo=glm::vec3(target.block.x,target.block.y,target.block.z)-origin-glm::vec3(0.003F);
        const glm::vec3 hi=lo+glm::vec3(1.006F);
        std::array<glm::vec3,8> corners{};
        for(int i=0;i<8;++i) corners[static_cast<std::size_t>(i)]={i&1?hi.x:lo.x,i&2?hi.y:lo.y,i&4?hi.z:lo.z};
        std::array<glm::vec3,24> lines{};
        std::size_t n=0;
        for(int i=0;i<8;++i) for(int bit=1;bit<=4;bit*=2) if(!(i&bit)) {
            lines[n++]=corners[static_cast<std::size_t>(i)]; lines[n++]=corners[static_cast<std::size_t>(i|bit)];
        }
        glUseProgram(lineProgram); glUniformMatrix4fv(lineVpLocation,1,GL_FALSE,glm::value_ptr(vp));
        glBindVertexArray(lineVao); glBindBuffer(GL_ARRAY_BUFFER,lineVbo);
        glBufferData(GL_ARRAY_BUFFER,sizeof(lines),lines.data(),GL_STREAM_DRAW);
        glDrawArrays(GL_LINES,0,24);
    }
    void buildModels(const Creatures& scene,glm::dvec3 origin) {
        models.clear();
        ModelBuilder builder{models};
        for(const auto& c:scene.creatures()) builder.creature(c,glm::vec3(c.position-origin));
        for(const auto& shot:scene.projectiles()) {
            const auto at=glm::translate(glm::mat4(1.0F),glm::vec3(shot.position-origin));
            const auto spun=glm::rotate(at,static_cast<float>(shot.life)*9.0F,glm::normalize(glm::vec3(1,2,0.5F)));
            builder.box(spun,glm::vec3(-0.17F),glm::vec3(0.17F),1.0F,shot.reflected?glm::vec3(1.0F,0.97F,0.85F):glm::vec3(1.0F,0.42F,0.08F),true);
        }
        for(const auto& p:scene.particles())
            builder.box(glm::translate(glm::mat4(1.0F),glm::vec3(p.position-origin)),glm::vec3(-p.size),glm::vec3(p.size),1.0F,p.color,p.glowing);
    }
    void hud(const Player& player,int width,int height,const HudState& state) {
        ui.clear();
        // One UI unit is one window pixel: fractional scaling drops bitmap font rows.
        // Nine slots need 618 units, which fits the 640px minimum window width.
        const float w=static_cast<float>(width),h=static_cast<float>(height);
        rect(20,20,278,70,Panel); rect(20,20,3,70,Accent);
        text(36,32,"ASHFALL",3,Ink); text(37,61,"A WORLD WORTH LEAVING BEHIND",1,Muted);
        char buffer[256];
        std::snprintf(buffer,sizeof(buffer),"%.0F FPS  /  %.1F MS",state.fps,state.frameMs);
        const float fpsWidth=static_cast<float>(std::string_view(buffer).size())*12+26;
        rect(w-20-fpsWidth,20,fpsWidth,44,Panel); text(w-6-fpsWidth,34,buffer,2,state.fps>=58?Ink:Accent);
        if(state.help && !state.paused) {
            rect(20,106,284,164,Panel);
            text(34,120,"FIELD GUIDE",2,Accent);
            text(34,147,"WASD MOVE  /  MOUSE LOOK",1.5F);
            text(34,165,"SPACE JUMP  /  SHIFT SPRINT",1.5F);
            text(34,183,"HOLD LMB MINE  /  RMB BUILD",1.5F);
            text(34,201,"LMB STRIKE  /  PARRY SHOTS",1.5F);
            text(34,219,"F FIRE 1 IRON ORE",1.5F);
            text(34,237,"1-9 SELECT  /  F1 HIDE GUIDE",1.5F);
        }
        if(state.debug) {
            rect(20,state.help?284:106,370,103,Panel);
            const float y=state.help?296.0F:118.0F;
            std::snprintf(buffer,sizeof(buffer),"XYZ %.1F %.1F %.1F",player.state().x,player.state().y,player.state().z);
            text(32,y,buffer,1.5F);
            std::snprintf(buffer,sizeof(buffer),"CHUNKS %zu  JOBS %zu  EDITS %zu",state.world.resident,state.world.pending,state.world.dirtyEdits);
            text(32,y+20,buffer,1.5F);
            std::snprintf(buffer,sizeof(buffer),"DRAWS %zu  TRI %zu  GPU %.1F MB",statistics.drawCalls,statistics.triangles,statistics.meshBytes/1048576.0);
            text(32,y+40,buffer,1.5F);
            std::snprintf(buffer,sizeof(buffer),"GEN %.2F MS  MESH %.2F MS",state.world.lastGenerationMs,state.world.lastMeshMs);
            text(32,y+60,buffer,1.5F);
        }
        const float slot=62,gap=5,total=9*slot+8*gap,left=(w-total)/2,top=h-91;
        rect(left-10,top-10,total+20,82,Panel);
        const float health=static_cast<float>(std::clamp(player.state().health/Player::MaxHealth,0.0,1.0));
        rect(left-10,top-32,total+20,20,Panel);
        rect(left-8,top-30,(total+16)*health,16,health>0.3F?glm::vec4(0.78F,0.06F,0.05F,1):Accent);
        text(left-2,top-29,"HP "+std::to_string(static_cast<int>(std::ceil(player.state().health))),2,Ink);
        for(int i=0;i<9;++i) {
            const float x=left+i*(slot+gap);
            const bool selected=i==player.state().selected;
            rect(x,top,slot,slot,selected?glm::vec4(0.30F,0.06F,0.05F,1):glm::vec4(0.09F,0.07F,0.08F,1));
            if(selected) { rect(x,top+slot-3,slot,3,Accent); rect(x,top,slot,2,Accent); }
            const auto block=Hotbar[static_cast<std::size_t>(i)];
            const auto& rgb=info(block).color;
            const glm::vec4 color{rgb[0]/255.0F,rgb[1]/255.0F,rgb[2]/255.0F,1};
            rect(x+19,top+13,25,22,color); rect(x+19,top+29,25,6,color*glm::vec4(0.7F,0.7F,0.7F,1));
            text(x+5,top+5,std::to_string(i+1),1,Muted);
            const auto count=player.state().inventory[static_cast<std::size_t>(block)];
            centered(x+slot/2,top+44,count>999?"999+":std::to_string(count),1.5F,count?Ink:Muted);
        }
        const Block selected=Hotbar[static_cast<std::size_t>(player.state().selected)];
        centered(w/2,top-54,info(selected).name,2,Ink);
        const float hintY=w>=1190?h-22:h-139; // clear of the hotbar in narrow windows
        text(20,hintY,"R  LOG > 4 PLANKS    G  2 SAND + ORE > GLASS",1,Ink);
        const std::string right="F5 SAVE  /  F9 RELOAD  /  ESC PAUSE";
        text(w-static_cast<float>(right.size())*6-20,hintY,right,1,Ink);
        if(!state.paused && !player.dead()) {
            rect(w/2-6,h/2,4,1,Ink); rect(w/2+3,h/2,4,1,Ink);
            rect(w/2,h/2-6,1,4,Ink); rect(w/2,h/2+3,1,4,Ink);
            if(!state.enemy.empty()) {
                centered(w/2,h/2+26,state.enemy,1.5F,Accent);
                rect(w/2-42,h/2+45,84,4,Panel); rect(w/2-42,h/2+45,84*state.enemyHealth,4,Accent);
            } else if(state.target) {
                centered(w/2,h/2+26,info(state.target->material).name,1.5F);
                if(player.miningProgress()>0) {
                    rect(w/2-42,h/2+45,84,4,Panel);
                    rect(w/2-42,h/2+45,84*player.miningProgress(),4,Accent);
                }
            }
        }
        if(!state.message.empty()) {
            const float length=std::min(static_cast<float>(state.message.size())*9.0F,w-60);
            rect((w-length)/2-12,h-182,length+24,29,Panel);
            centered(w/2,h-173,state.message,1.5F,Accent);
        }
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
            centered(w/2,h/2+116,"BUILD SOMETHING THAT OUTLASTS YOU.",1.5F,Muted);
        }
        glUseProgram(uiProgram); glUniform2f(uiSizeLocation,w,h);
        glBindVertexArray(uiVao); glBindBuffer(GL_ARRAY_BUFFER,uiVbo);
        glBufferData(GL_ARRAY_BUFFER,static_cast<GLsizeiptr>(ui.size()*sizeof(UiVertexData)),ui.data(),GL_STREAM_DRAW);
        glDrawArrays(GL_TRIANGLES,0,static_cast<GLsizei>(ui.size()));
    }
};

Renderer::Renderer() : impl_(std::make_unique<Impl>()) { impl_->initialize(); }
Renderer::~Renderer() = default;
void Renderer::sync(std::vector<MeshUpdate> updates,std::span<const ChunkPos> resident) {
    std::unordered_set<ChunkPos,ChunkHash> keep(resident.begin(),resident.end());
    std::erase_if(impl_->meshes,[&](const auto& pair){return !keep.contains(pair.first);});
    for(auto& update:updates) if(keep.contains(update.pos)) impl_->meshes[update.pos].upload(update.mesh);
}
void Renderer::draw(const Player& player,int width,int height,const RenderStyle& style,const HudState& hud,const Creatures* creatures) {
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
    const auto eye=player.eye();
    const glm::dvec3 worldOrigin{std::floor(eye.x/ChunkSize)*ChunkSize,0,std::floor(eye.z/ChunkSize)*ChunkSize};
    const glm::vec3 localEye=glm::vec3(eye-worldOrigin);
    const float farPlane=static_cast<float>((hud.radius+2)*ChunkSize);
    const auto projection=glm::perspective(glm::radians(72.0F),static_cast<float>(width)/height,0.06F,farPlane);
    const auto view=glm::lookAt(localEye,localEye+glm::vec3(player.direction()),glm::vec3(0,1,0));
    const auto vp=projection*view;
    const auto frustum=planes(vp);
    glUseProgram(r.terrainProgram);
    glUniformMatrix4fv(r.vpLocation,1,GL_FALSE,glm::value_ptr(vp));
    glUniform3fv(r.eyeLocation,1,glm::value_ptr(localEye)); 
    glUniform3fv(r.horizonLocation,1,glm::value_ptr(horizon)); glUniform3fv(r.zenithLocation,1,glm::value_ptr(zenith));
    glUniform1f(r.dayLocation,daylight);
    glUniform2f(r.rangeLocation,hud.radius*ChunkSize*0.55F,static_cast<float>(hud.radius*ChunkSize));
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D_ARRAY,r.tiles);
    r.statistics={};
    // Front-to-back column order encourages early depth rejection on older GPUs.
    struct Draw { ChunkPos pos; GpuMesh* mesh; float distance; };
    std::vector<Draw> draws; draws.reserve(r.meshes.size());
    for(auto& [pos,mesh]:r.meshes) {
        r.statistics.meshBytes+=mesh.bytes;
        const glm::vec3 offset=glm::vec3(glm::dvec3(pos.x*ChunkSize,0,pos.z*ChunkSize)-worldOrigin);
        if(mesh.count && visible(frustum,offset,offset+glm::vec3(ChunkSize,WorldHeight,ChunkSize))) {
            const auto delta=offset+glm::vec3(8,0,8)-glm::vec3(localEye.x,0,localEye.z);
            draws.push_back({pos,&mesh,glm::dot(delta,delta)});
        }
    }
    std::sort(draws.begin(),draws.end(),[](const Draw& a,const Draw& b){return a.distance<b.distance;});
    for(const auto& draw:draws) {
        const glm::vec3 offset=glm::vec3(glm::dvec3(draw.pos.x*ChunkSize,0,draw.pos.z*ChunkSize)-worldOrigin);
        glUniform3fv(r.offsetLocation,1,glm::value_ptr(offset)); glBindVertexArray(draw.mesh->vao);
        glDrawElements(GL_TRIANGLES,draw.mesh->count,GL_UNSIGNED_INT,nullptr);
        ++r.statistics.drawCalls; r.statistics.triangles+=static_cast<std::size_t>(draw.mesh->count)/3;
    }
    if(creatures) r.buildModels(*creatures,worldOrigin);
    else r.models.clear();
    if(!r.models.empty()) {
        glUseProgram(r.modelProgram); glBindVertexArray(r.modelVao); glBindBuffer(GL_ARRAY_BUFFER,r.modelVbo);
        glBufferData(GL_ARRAY_BUFFER,static_cast<GLsizeiptr>(r.models.size()*sizeof(ModelVertex)),r.models.data(),GL_STREAM_DRAW);
        glUniformMatrix4fv(r.modelVpLocation,1,GL_FALSE,glm::value_ptr(vp));
        glUniform3fv(r.modelEyeLocation,1,glm::value_ptr(localEye));
        glUniform2f(r.modelSnapLocation,r.sceneWidth*0.25F,r.sceneHeight*0.25F); // two scene pixels
        glUniform1f(r.modelDayLocation,daylight);
        glUniform2f(r.modelRangeLocation,hud.radius*ChunkSize*0.55F,static_cast<float>(hud.radius*ChunkSize));
        glUniform3fv(r.modelHorizonLocation,1,glm::value_ptr(horizon)); glUniform3fv(r.modelZenithLocation,1,glm::value_ptr(zenith));
        glDrawArrays(GL_TRIANGLES,0,static_cast<GLsizei>(r.models.size()));
        ++r.statistics.drawCalls; r.statistics.triangles+=r.models.size()/3;
    }
    // Sky last: terrain depth rejects hidden pixels before the costlier noise runs.
    const auto inverseView=glm::inverse(projection*glm::mat4(glm::mat3(view)));
    glUseProgram(r.skyProgram); glBindVertexArray(r.screenVao);
    glUniformMatrix4fv(r.skyInverseLocation,1,GL_FALSE,glm::value_ptr(inverseView));
    glUniform3fv(r.skySunLocation,1,glm::value_ptr(sun));
    glUniform3fv(r.skyHorizonLocation,1,glm::value_ptr(horizon)); glUniform3fv(r.skyZenithLocation,1,glm::value_ptr(zenith));
    glDrawArrays(GL_TRIANGLES,0,3);
    if(hud.target && !hud.paused) r.outline(*hud.target,glm::vec3(worldOrigin),vp);
    glBindFramebuffer(GL_FRAMEBUFFER,0); glViewport(0,0,width,height);
    glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
    glUseProgram(r.postProgram); glBindVertexArray(r.screenVao); glBindTexture(GL_TEXTURE_2D,r.colorTexture);
    glUniform1f(r.postLevelsLocation,static_cast<float>(style.colorLevels)); glUniform1i(r.postDitherLocation,style.dither);
    glDrawArrays(GL_TRIANGLES,0,3);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
    r.hud(player,width,height,hud);
    glBindVertexArray(0);
}
RenderStats Renderer::stats() const { return impl_->statistics; }
} // namespace ashfall
