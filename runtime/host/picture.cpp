// SPDX-License-Identifier: GPL-3.0-or-later
#include "picture.h"

#include "beam_shader.h"
#include "lang/lang.h"

#include <SDL3/SDL.h>
#define GL_GLEXT_PROTOTYPES 1   // declarations only (for decltype): everything is loaded through SDL
#include <SDL3/SDL_opengl.h>
#include <sys/stat.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <algorithm>
#include <atomic>
#include <memory>
#include <sstream>
#include <thread>
#include <tuple>
#include <unordered_map>

namespace hk::host::picture {

namespace {

#define HK_GL_FUNCS(X)                                                                                         \
    X(glGetString) X(glGetError) X(glViewport) X(glClearColor) X(glClear) X(glEnable) X(glDisable)             \
    X(glGenTextures) X(glDeleteTextures) X(glBindTexture) X(glTexImage2D) X(glTexSubImage2D)                  \
    X(glTexParameteri) X(glGenerateMipmap) X(glPixelStorei) X(glActiveTexture) X(glGenFramebuffers)           \
    X(glDeleteFramebuffers) X(glBindFramebuffer) X(glFramebufferTexture2D) X(glCheckFramebufferStatus)        \
    X(glCreateShader) X(glShaderSource) X(glCompileShader) X(glGetShaderiv) X(glGetShaderInfoLog)             \
    X(glDeleteShader) X(glCreateProgram) X(glAttachShader) X(glLinkProgram) X(glGetProgramiv)                 \
    X(glGetProgramInfoLog) X(glDeleteProgram) X(glUseProgram) X(glGetUniformLocation) X(glGetActiveUniform)   \
    X(glGetActiveUniformsiv) X(glGetUniformBlockIndex) X(glGetActiveUniformBlockiv) X(glUniformBlockBinding)  \
    X(glUniform1i) X(glUniform1f) X(glUniform1ui) X(glUniform4f) X(glUniformMatrix4fv) X(glGenBuffers)        \
    X(glDeleteBuffers) X(glBindBuffer) X(glBufferData) X(glBufferSubData) X(glBindBufferBase)                 \
    X(glGenVertexArrays) X(glBindVertexArray) X(glDeleteVertexArrays) X(glVertexAttribPointer)                \
    X(glEnableVertexAttribArray) X(glDrawArrays) X(glGenSamplers) X(glDeleteSamplers) X(glBindSampler)        \
    X(glSamplerParameteri) X(glReadPixels) X(glGenQueries) X(glDeleteQueries) X(glBeginQuery)   \
    X(glEndQuery) X(glGetQueryObjectiv) X(glGetQueryObjectui64v) X(glBlendFunc) X(glQueryCounter)     \
    X(glFinish)

struct Gl {
#define X(f) decltype(&::f) f = nullptr;
    HK_GL_FUNCS(X)
#undef X
} gl;

bool load_gl() {
#define X(f)                                                            \
    gl.f = reinterpret_cast<decltype(gl.f)>(SDL_GL_GetProcAddress(#f)); \
    if (!gl.f) { fprintf(stderr, "picture: OpenGL has no %s\n", #f); return false; }
    HK_GL_FUNCS(X)
#undef X
    return true;
}

std::string read_file(const std::string &path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

std::string trim(std::string s, const char *ws = " \t\r\"") {
    s.erase(0, s.find_first_not_of(ws));
    s.erase(s.find_last_not_of(ws) + 1);
    return s;
}

// `key = value` lines, # comments (a .slangp, a .params file)
std::map<std::string, std::string> read_keys(const std::string &path, bool *ok = nullptr) {
    std::map<std::string, std::string> out;
    std::ifstream f(path);
    if (ok) *ok = bool(f);
    std::string line;
    while (std::getline(f, line)) {
        auto hash = line.find('#');
        if (hash != std::string::npos) line.resize(hash);
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        out[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }
    return out;
}

// A program being built: its shaders compiled and the program linked (build_start asks; the driver
// may do it in threads of its own; build_finish takes it, waiting for it if need be)
struct Building {
    GLuint vs = 0, fs = 0, prog = 0;
};

Building build_start(const std::string &vs_src, const std::string &fs_src) {
    Building b;
    auto shader = [](GLenum type, const std::string &src) {
        GLuint s = gl.glCreateShader(type);
        const char *p = src.c_str();
        gl.glShaderSource(s, 1, &p, nullptr);
        gl.glCompileShader(s);
        return s;
    };
    b.vs = shader(GL_VERTEX_SHADER, vs_src);
    b.fs = shader(GL_FRAGMENT_SHADER, fs_src);
    b.prog = gl.glCreateProgram();
    gl.glAttachShader(b.prog, b.vs);
    gl.glAttachShader(b.prog, b.fs);
    gl.glLinkProgram(b.prog);
    return b;
}

void build_drop(Building &b) {
    if (b.vs) gl.glDeleteShader(b.vs);
    if (b.fs) gl.glDeleteShader(b.fs);
    if (b.prog) gl.glDeleteProgram(b.prog);
    b = Building();
}

// The program, or 0 (the compiler's or the linker's message printed)
GLuint build_finish(Building &b, const std::string &what) {
    char log[4096];
    for (auto [s, kind] : {std::pair{b.vs, " (vertex)"}, std::pair{b.fs, " (fragment)"}}) {
        GLint ok = 0;
        gl.glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            gl.glGetShaderInfoLog(s, sizeof log, nullptr, log);
            fprintf(stderr, "picture: %s%s does not compile:\n%s\n", what.c_str(), kind, log);
            build_drop(b);
            return 0;
        }
    }
    GLint ok = 0;
    gl.glGetProgramiv(b.prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        gl.glGetProgramInfoLog(b.prog, sizeof log, nullptr, log);
        fprintf(stderr, "picture: %s does not link:\n%s\n", what.c_str(), log);
        build_drop(b);
        return 0;
    }
    gl.glDeleteShader(b.vs);
    gl.glDeleteShader(b.fs);
    const GLuint p = b.prog;
    b = Building();
    return p;
}

GLuint link(const std::string &vs_src, const std::string &fs_src, const std::string &what) {
    Building b = build_start(vs_src, fs_src);
    return build_finish(b, what);
}

GLenum wrap_mode(const std::string &s) {
    if (s == "clamp_to_edge") return GL_CLAMP_TO_EDGE;
    if (s == "repeat") return GL_REPEAT;
    if (s == "mirrored_repeat") return GL_MIRRORED_REPEAT;
    return GL_CLAMP_TO_BORDER;   // RetroArch's default (transparent black)
}

// How a texture is sampled; one GL sampler object per kind.
struct Sampling {
    bool linear = true, mip = false;
    GLenum wrap = GL_CLAMP_TO_BORDER;
};

GLuint sampler_for(const Sampling &s) {
    static std::map<std::tuple<bool, bool, GLenum>, GLuint> cache;
    auto key = std::make_tuple(s.linear, s.mip, s.wrap);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    GLuint id = 0;
    gl.glGenSamplers(1, &id);
    gl.glSamplerParameteri(id, GL_TEXTURE_MAG_FILTER, s.linear ? GL_LINEAR : GL_NEAREST);
    gl.glSamplerParameteri(id, GL_TEXTURE_MIN_FILTER, s.mip ? (s.linear ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST)
                                                            : (s.linear ? GL_LINEAR : GL_NEAREST));
    gl.glSamplerParameteri(id, GL_TEXTURE_WRAP_S, s.wrap);
    gl.glSamplerParameteri(id, GL_TEXTURE_WRAP_T, s.wrap);
    cache[key] = id;
    return id;
}

// mat4, column-major: the pass's quad (0..1) to clip space; `flip`: top row first (the window)
void mvp(float m[16], bool flip) {
    static const float base[16] = {2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1, 0, -1, -1, 0, 1};
    memcpy(m, base, sizeof base);
    if (flip) {
        m[5] = -2;
        m[13] = 1;
    }
}

struct Param {
    std::string name, label;
    float def = 0, value = 0;
    float min = 0, max = 0, step = 0;   // parameters.txt's; a heading ("--- Signal ---") has min == max
    float preset = 0;                   // the shader's and HIRAKU's defaults (hiraku.params, -<k>khz)
    float saved = 0;                    // ... and the settings folders' files over them
    bool touched = false;               // changed in the game (set_setting), not saved yet
};
unsigned g_settings_gen = 0;   // turns when a preset's settings are read again (settings_generation)

// A texture a pass can read: the frame, a frame before it (OriginalHistoryN), a pass output, a
// pass's output a frame ago (PassFeedbackN, <alias>Feedback), a preset texture.
enum Src { S_ORIGINAL, S_HISTORY, S_PASS, S_FEEDBACK, S_LUT };

struct Bind {
    enum Kind { MVP, SIZE, FRAMECOUNT, FRAMEDIR, PARAM } kind;
    bool in_ubo;
    GLint loc = -1, offset = 0;
    GLenum type = GL_FLOAT;
    Src src = S_ORIGINAL;   // SIZE: of which texture (S_PASS with idx -1: this pass's output,
    int idx = 0;            //       -2: the final viewport; S_HISTORY: frames ago); PARAM: index into params
};

struct SamplerUse {
    int unit;
    Src src;
    int idx;
};

struct Target {
    GLuint tex = 0, fbo = 0;
    int w = 0, h = 0;
    GLenum fmt = GL_RGBA8;
    bool mip = false;
};

struct Pass {
    std::string alias, format;
    bool srgb = false, fp = false, mipmap_input = false;
    bool has_linear = false, linear = true;
    std::string wrap = "clamp_to_border";
    std::string type_x, type_y;   // source, viewport, absolute
    float scale_x = 1, scale_y = 1;
    int frame_count_mod = 0;
    GLuint prog = 0, ubo = 0;
    GLint ubo_size = 0;
    std::vector<uint8_t> ubo_data;
    std::vector<Bind> binds;
    std::vector<SamplerUse> samplers;
    Target out;
    bool feedback = false;   // a pass reads its output a frame ago: kept in `prev` (swapped each frame)
    Target prev;
    int w = 0, h = 0;   // this frame's size
};

struct Lut {
    std::string name;
    GLuint tex = 0;
    int w = 0, h = 0;
    Sampling sampling;
    SDL_Surface *pixels = nullptr;   // read, not yet a texture (R, G, B, A bytes)
};

GLuint g_vao = 0, g_vbo = 0, g_plain = 0, g_over = 0, g_over_tex = 0;
// Each window draws its own picture (draw's view: Keyboardmania's two monitors in two windows):
// its frame's texture and size here, with the frames before it as far back as a preset reads
// (OriginalHistoryN), its preset chains (their pass sizes) in g_chain
struct Image {
    GLuint tex = 0;
    int w = 0, h = 0;
};
struct Frame {
    std::vector<Image> ring = std::vector<Image>(1);   // ring[head]: the frame (Original); k on: k frames ago
    size_t head = 0;
    uint64_t number = UINT64_MAX;   // the game frame it is (draw's `frame`)
    uint64_t count = 0;             // frames drawn (FrameCount when draw isn't told the game's)
    Image &ago(size_t k) { return ring[(head + k) % ring.size()]; }
};
Frame g_frames[2];
int g_view = 0;
Frame *g_cur = &g_frames[0];
std::string g_shaders_dir;
std::vector<std::string> g_config_dirs;
int g_monitor_khz = 0;   // set_monitor: the cabinet's monitor, for shaders/<name>/hiraku-<k>khz.params
bool g_ok = false;
GLuint g_window_fbo = 0;   // the window's picture goes here (set_window_fbo: DXGI's, on Windows)
uint32_t g_draws = 0;
uint32_t g_snap_frame = UINT32_MAX, g_snap_last = UINT32_MAX;   // HK_PICTURE_SNAP=FRAME[-LAST],FILE
std::string g_snap_path;
std::vector<uint64_t> g_wsnap_frames;   // HK_WINDOW_SNAP=FRAME[+FRAME...],FILE (the frames left, the last first)
std::string g_wsnap_path;
bool g_wsnap_many = false;              // ... more than one: FILE-<frame>.ppm each

class Chain {
public:
    std::string name;
    bool load(const std::string &dir);   // all at once: read, then upload until done, then finish
    // In steps: read: the files (no OpenGL); upload: one preset texture or one pass's program asked
    // for, true when nothing is left; finish: the programs' inputs found (waits for the driver).
    // The settings (read_params) are read once the chain is in use (install).
    bool read(const std::string &dir);
    bool upload();
    bool finish();
    // next: a new frame (the passes' feedback turns over); frame: FrameCount; fbo: where the picture
    // goes (0: the window, else a win_w x win_h target)
    void draw(int w, int h, int x, int y, int vw, int vh, int win_w, int win_h, bool next, uint32_t frame, GLuint fbo = 0);
    size_t history() const { return m_history; }   // how many frames it reads: 1 + the oldest OriginalHistoryN
    void check_params();   // read the parameter files again if one changed
    void read_params();
    std::vector<Param> &params() { return m_params; }
    const std::string &dir() const { return m_dir; }
    ~Chain();

private:
    std::string m_dir;
    std::vector<Pass> m_passes;
    std::vector<Lut> m_luts;
    std::vector<std::pair<std::string, std::string>> m_src;   // each pass's vertex and fragment shader
    std::vector<Building> m_build;                            // each pass's program, being built
    size_t m_uploaded = 0;                                    // upload's steps taken
    std::vector<Param> m_params;
    std::vector<std::pair<std::string, time_t>> m_param_files;   // and their mtimes
    size_t m_history = 1;
    int m_vw = 0, m_vh = 0;
    // HK_PICTURE_PASSES=1: each pass's GPU time (timestamps after each, read back at once: slows the
    // drawing, for finding a preset's costly passes); the averages printed at exit
    std::vector<GLuint> m_stamps;
    std::vector<double> m_pass_ms;
    uint64_t m_timed = 0;

    bool resolve(const std::string &name, Src &src, int &idx, int pass) const;
    Sampling sampling_of(Src src, int idx) const;
    void size_of(Src src, int idx, int pass, int &w, int &h) const;
    bool link_pass(int i);
    void target(Target &t, int i, int w, int h, GLenum fmt, bool mip);
};

bool g_pass_times = false;

Chain::~Chain() {
    if (m_timed > 30) {
        fprintf(stderr, "picture: %s, GPU time per pass over %llu frames:", name.c_str(), (unsigned long long)m_timed - 30);
        for (size_t i = 0; i < m_pass_ms.size(); i++)
            fprintf(stderr, " %zu: %.3f ms (%dx%d)%s", i, m_pass_ms[i] / (m_timed - 30), m_passes[i].w, m_passes[i].h,
                    i + 1 < m_pass_ms.size() ? "," : "\n");
    }
    if (!m_stamps.empty()) gl.glDeleteQueries((GLsizei)m_stamps.size(), m_stamps.data());
    for (auto &b : m_build) build_drop(b);
    for (auto &p : m_passes) {
        if (p.prog) gl.glDeleteProgram(p.prog);
        if (p.ubo) gl.glDeleteBuffers(1, &p.ubo);
        if (p.out.tex) gl.glDeleteTextures(1, &p.out.tex);
        if (p.out.fbo) gl.glDeleteFramebuffers(1, &p.out.fbo);
        if (p.prev.tex) gl.glDeleteTextures(1, &p.prev.tex);
        if (p.prev.fbo) gl.glDeleteFramebuffers(1, &p.prev.fbo);
    }
    for (auto &l : m_luts) {
        if (l.tex) gl.glDeleteTextures(1, &l.tex);
        if (l.pixels) SDL_DestroySurface(l.pixels);
    }
}

// `prefix` then a number (OriginalHistory3, PassFeedback0): the number, else -1
int numbered(const std::string &name, const char *prefix) {
    const size_t n = strlen(prefix);
    if (name.size() <= n || name.compare(0, n, prefix) != 0) return -1;
    for (size_t i = n; i < name.size(); i++)
        if (!isdigit((unsigned char)name[i])) return -1;
    return atoi(name.c_str() + n);
}

// A sampler or size name: Original, OriginalHistoryN, Source, PassOutputN, PassFeedbackN, an alias,
// an alias + Feedback, a preset texture. A pass reads the outputs of the passes before it, and the
// output a frame ago of any pass (itself included).
bool Chain::resolve(const std::string &name, Src &src, int &idx, int pass) const {
    if (name == "Original") { src = S_ORIGINAL; return true; }
    if (int k = numbered(name, "OriginalHistory"); k >= 0) {
        src = k ? S_HISTORY : S_ORIGINAL;
        idx = k;
        return true;
    }
    if (int k = numbered(name, "PassFeedback"); k >= 0) {
        src = S_FEEDBACK;
        idx = k;
        return k < (int)m_passes.size();
    }
    if (name == "Source") {
        if (pass == 0) src = S_ORIGINAL;
        else { src = S_PASS; idx = pass - 1; }
        return true;
    }
    if (name.rfind("PassOutput", 0) == 0 && name.size() > 10 && isdigit((unsigned char)name[10])) {
        src = S_PASS;
        idx = atoi(name.c_str() + 10);
        return idx < pass;
    }
    for (int i = 0; i < pass; i++)
        if (!m_passes[i].alias.empty() && m_passes[i].alias == name) { src = S_PASS; idx = i; return true; }
    if (name.size() > 8 && name.compare(name.size() - 8, 8, "Feedback") == 0) {
        const std::string alias = name.substr(0, name.size() - 8);
        for (size_t i = 0; i < m_passes.size(); i++)
            if (m_passes[i].alias == alias) { src = S_FEEDBACK; idx = (int)i; return true; }
    }
    for (size_t k = 0; k < m_luts.size(); k++)
        if (m_luts[k].name == name) { src = S_LUT; idx = (int)k; return true; }
    return false;
}

// RetroArch: a pass's output (and the frame) is read with the filter, wrap mode and mipmaps
// of the pass after it; its output a frame ago as its output, the frames before as the frame.
Sampling Chain::sampling_of(Src src, int idx) const {
    if (src == S_LUT) return m_luts[idx].sampling;
    int next = src == S_ORIGINAL || src == S_HISTORY ? 0 : idx + 1;
    Sampling s;
    if (next < (int)m_passes.size()) {
        const Pass &p = m_passes[next];
        s.linear = p.has_linear ? p.linear : true;
        s.mip = p.mipmap_input;
        s.wrap = wrap_mode(p.wrap);
    }
    return s;
}

void Chain::size_of(Src src, int idx, int pass, int &w, int &h) const {
    switch (src) {
    case S_ORIGINAL: w = g_cur->ago(0).w; h = g_cur->ago(0).h; break;
    case S_HISTORY: {   // a frame not drawn yet (the first frames): the frame's size, its picture black
        const Image &im = g_cur->ago((size_t)idx);
        w = im.tex ? im.w : g_cur->ago(0).w;
        h = im.tex ? im.h : g_cur->ago(0).h;
        break;
    }
    case S_FEEDBACK: {
        const Pass &p = m_passes[idx];
        w = p.prev.tex ? p.prev.w : p.w;
        h = p.prev.tex ? p.prev.h : p.h;
        break;
    }
    case S_LUT: w = m_luts[idx].w; h = m_luts[idx].h; break;
    case S_PASS:
        if (idx == -2) { w = m_vw; h = m_vh; }
        else { const Pass &p = m_passes[idx < 0 ? pass : idx]; w = p.w; h = p.h; }
        break;
    }
}

bool Chain::link_pass(int i) {
    Pass &p = m_passes[i];
    p.prog = build_finish(m_build[i], name + " pass " + std::to_string(i));
    if (!p.prog) return false;
    gl.glUseProgram(p.prog);
    GLuint block = gl.glGetUniformBlockIndex(p.prog, "UBO");
    if (block != GL_INVALID_INDEX) {
        gl.glGetActiveUniformBlockiv(p.prog, block, GL_UNIFORM_BLOCK_DATA_SIZE, &p.ubo_size);
        gl.glUniformBlockBinding(p.prog, block, 0);
        p.ubo_data.assign(p.ubo_size, 0);
        gl.glGenBuffers(1, &p.ubo);
        gl.glBindBuffer(GL_UNIFORM_BUFFER, p.ubo);
        gl.glBufferData(GL_UNIFORM_BUFFER, p.ubo_size, nullptr, GL_DYNAMIC_DRAW);
    }
    GLint n = 0;
    gl.glGetProgramiv(p.prog, GL_ACTIVE_UNIFORMS, &n);
    int unit = 0;
    for (GLuint u = 0; u < (GLuint)n; u++) {
        char full[256];
        GLint size = 0, blk = -1, off = 0;
        GLenum type = 0;
        gl.glGetActiveUniform(p.prog, u, sizeof full, nullptr, &size, &type, full);
        gl.glGetActiveUniformsiv(p.prog, 1, &u, GL_UNIFORM_BLOCK_INDEX, &blk);
        gl.glGetActiveUniformsiv(p.prog, 1, &u, GL_UNIFORM_OFFSET, &off);
        std::string member = full;
        if (auto dot = member.rfind('.'); dot != std::string::npos) member = member.substr(dot + 1);
        Bind b{};
        b.in_ubo = blk >= 0;
        b.offset = off;
        b.type = type;
        if (!b.in_ubo) b.loc = gl.glGetUniformLocation(p.prog, full);
        if (type == GL_SAMPLER_2D) {
            Src src;
            int idx = 0;
            if (!resolve(member, src, idx, i)) {
                fprintf(stderr, "picture: %s pass %d reads %s, which HIRAKU doesn't provide: black\n", name.c_str(), i, member.c_str());
                src = S_LUT;
                idx = -1;
            }
            if (src == S_FEEDBACK) m_passes[idx].feedback = true;
            if (src == S_HISTORY) m_history = std::max(m_history, (size_t)idx + 1);
            gl.glUniform1i(b.loc, unit);
            p.samplers.push_back({unit++, src, idx});
            continue;
        }
        if (member == "MVP") b.kind = Bind::MVP;
        else if (member == "FrameCount") b.kind = Bind::FRAMECOUNT;
        else if (member == "FrameDirection") b.kind = Bind::FRAMEDIR;
        else if (member.size() > 4 && member.compare(member.size() - 4, 4, "Size") == 0) {
            std::string base = member.substr(0, member.size() - 4);
            b.kind = Bind::SIZE;
            if (base == "Output") { b.src = S_PASS; b.idx = -1; }
            else if (base == "FinalViewport") { b.src = S_PASS; b.idx = -2; }
            else if (!resolve(base, b.src, b.idx, i)) {
                fprintf(stderr, "picture: %s pass %d: unknown size %s\n", name.c_str(), i, member.c_str());
                continue;
            }
        } else {
            b.kind = Bind::PARAM;
            b.idx = -1;
            for (size_t k = 0; k < m_params.size(); k++)
                if (m_params[k].name == member) b.idx = (int)k;
            if (b.idx < 0) continue;   // declared but not a parameter: 0, as in RetroArch
        }
        p.binds.push_back(b);
    }
    return true;
}

// A .params file's values over `prm`'s field `f`
template <typename F> void apply_params(const std::string &file, std::vector<Param> &params, F field) {
    bool ok = false;
    auto keys = read_keys(file, &ok);
    if (!ok) return;
    for (auto &prm : params) {
        auto it = keys.find(prm.name);
        if (it == keys.end()) continue;
        char *end = nullptr;
        float v = strtof(it->second.c_str(), &end);
        if (end != it->second.c_str()) field(prm) = v;
    }
}

void Chain::read_params() {
    for (auto &prm : m_params) prm.saved = prm.def;
    std::vector<std::string> files = {m_dir + "/hiraku.params"};
    if (g_monitor_khz) files.push_back(m_dir + "/hiraku-" + std::to_string(g_monitor_khz) + "khz.params");
    const size_t ours = files.size();   // the shader's own, then the settings folders'
    for (const auto &d : g_config_dirs) files.push_back(d + "/" + name + ".params");
    m_param_files.clear();
    for (size_t i = 0; i < files.size(); i++) {
        struct stat st {};
        m_param_files.push_back({files[i], stat(files[i].c_str(), &st) == 0 ? st.st_mtime : 0});
        apply_params(files[i], m_params, [](Param &p) -> float & { return p.saved; });
        if (i + 1 == ours)
            for (auto &prm : m_params) prm.preset = prm.saved;
    }
    for (auto &prm : m_params)   // a change made in the game stays until it's saved
        if (!prm.touched) prm.value = prm.saved;
    g_settings_gen++;
}

void Chain::check_params() {
    for (const auto &[f, mtime] : m_param_files) {
        struct stat st {};
        time_t now = stat(f.c_str(), &st) == 0 ? st.st_mtime : 0;
        if (now != mtime) {
            read_params();
            fprintf(stderr, "picture: %s settings read again\n", name.c_str());
            return;
        }
    }
}

bool Chain::load(const std::string &dir) {
    if (!read(dir)) return false;
    while (!upload()) {
    }
    return finish();
}

bool Chain::read(const std::string &dir) {
    m_dir = dir;
    bool ok = false;
    auto preset = read_keys(dir + "/preset.slangp", &ok);
    if (!ok) {
        fprintf(stderr, "picture: cannot read %s/preset.slangp\n", dir.c_str());
        return false;
    }
    {   // parameters.txt: name default min max step label
        std::ifstream f(dir + "/parameters.txt");
        std::string line;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream ls(line);
            Param prm;
            ls >> prm.name >> prm.def >> prm.min >> prm.max >> prm.step;
            std::getline(ls, prm.label);
            prm.label = trim(prm.label);
            prm.value = prm.preset = prm.saved = prm.def;
            m_params.push_back(prm);
        }
    }
    auto get = [&](const std::string &k, const std::string &def = "") {
        auto it = preset.find(k);
        return it == preset.end() ? def : it->second;
    };
    // the preset's textures
    std::string textures = get("textures");
    for (size_t s = 0; s < textures.size();) {
        size_t e = textures.find(';', s);
        if (e == std::string::npos) e = textures.size();
        Lut l;
        l.name = textures.substr(s, e - s);
        s = e + 1;
        if (l.name.empty()) continue;
        l.sampling.linear = get(l.name + "_linear") == "true";
        l.sampling.mip = get(l.name + "_mipmap") == "true";
        l.sampling.wrap = wrap_mode(get(l.name + "_wrap_mode"));
        std::string path = dir + "/" + get(l.name);
        SDL_Surface *img = SDL_LoadPNG(path.c_str());
        SDL_Surface *c = img ? SDL_ConvertSurface(img, SDL_PIXELFORMAT_ABGR8888) : nullptr;   // R, G, B, A bytes
        if (img) SDL_DestroySurface(img);
        if (!c) {
            fprintf(stderr, "picture: cannot read %s (%s)\n", path.c_str(), SDL_GetError());
            return false;
        }
        l.w = c->w;
        l.h = c->h;
        l.pixels = c;
        m_luts.push_back(l);
    }
    int n = atoi(get("shaders", "0").c_str());
    if (n <= 0) return false;
    m_passes.resize(n);
    for (int i = 0; i < n; i++) {
        Pass &p = m_passes[i];
        std::string k = std::to_string(i);
        p.alias = get("alias" + k);
        p.format = get("format" + k);
        p.srgb = get("srgb_framebuffer" + k) == "true";
        p.fp = get("float_framebuffer" + k) == "true";
        p.mipmap_input = get("mipmap_input" + k) == "true";
        p.has_linear = preset.count("filter_linear" + k) != 0;
        p.linear = get("filter_linear" + k) == "true";
        p.wrap = get("wrap_mode" + k, "clamp_to_border");
        p.frame_count_mod = atoi(get("frame_count_mod" + k, "0").c_str());
        std::string both = get("scale_type" + k);
        bool last = i == n - 1;
        p.type_x = get("scale_type_x" + k, both.empty() ? (last ? "viewport" : "source") : both);
        p.type_y = get("scale_type_y" + k, both.empty() ? (last ? "viewport" : "source") : both);
        std::string sc = get("scale" + k, "1.0");
        p.scale_x = (float)atof(get("scale_x" + k, sc).c_str());
        p.scale_y = (float)atof(get("scale_y" + k, sc).c_str());
    }
    for (int i = 0; i < n; i++) {
        std::string k = std::to_string(i);
        std::string vs = read_file(dir + "/" + get("shader" + k) + ".vert");
        std::string fs = read_file(dir + "/" + get("shader" + k) + ".frag");
        if (vs.empty() || fs.empty()) {
            fprintf(stderr, "picture: cannot read %s/%s.vert/.frag\n", dir.c_str(), get("shader" + k).c_str());
            return false;
        }
        m_src.emplace_back(std::move(vs), std::move(fs));
    }
    return true;
}

bool Chain::upload() {
    if (m_uploaded < m_luts.size()) {   // a preset texture
        Lut &l = m_luts[m_uploaded++];
        SDL_Surface *c = l.pixels;
        gl.glGenTextures(1, &l.tex);
        gl.glBindTexture(GL_TEXTURE_2D, l.tex);
        gl.glPixelStorei(GL_UNPACK_ROW_LENGTH, c->pitch / 4);
        gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, c->w, c->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, c->pixels);
        gl.glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        if (l.sampling.mip) gl.glGenerateMipmap(GL_TEXTURE_2D);
        else gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        SDL_DestroySurface(c);
        l.pixels = nullptr;
    } else if (m_build.size() < m_src.size()) {   // a pass's program
        auto &[vs, fs] = m_src[m_build.size()];
        m_build.push_back(build_start(vs, fs));
        vs.clear(), vs.shrink_to_fit(), fs.clear(), fs.shrink_to_fit();
        m_uploaded++;
    }
    return m_uploaded >= m_luts.size() && m_build.size() >= m_src.size();
}

bool Chain::finish() {
    // each pass's inputs found once every pass's alias is known: a pass may read a later pass's feedback
    for (int i = 0; i < (int)m_passes.size(); i++)
        if (!link_pass(i)) return false;
    m_build.clear();
    m_src.clear();
    if (m_passes.back().type_x != "viewport" || m_passes.back().type_y != "viewport" || m_passes.back().scale_x != 1 ||
        m_passes.back().scale_y != 1)
        fprintf(stderr, "picture: %s: the last pass is drawn at the viewport size\n", name.c_str());
    return true;
}

GLenum target_format(const Pass &p) {
    static const std::map<std::string, GLenum> formats = {
        {"R8G8B8A8_UNORM", GL_RGBA8},        {"R8G8B8A8_SRGB", GL_SRGB8_ALPHA8},
        {"A2B10G10R10_UNORM_PACK32", GL_RGB10_A2}, {"R16G16B16A16_SFLOAT", GL_RGBA16F},
        {"R32G32B32A32_SFLOAT", GL_RGBA32F}, {"R16G16B16A16_UNORM", GL_RGBA16},
    };
    if (!p.format.empty()) {
        auto it = formats.find(p.format);
        if (it != formats.end()) return it->second;
        fprintf(stderr, "picture: format %s: 8 bits instead\n", p.format.c_str());
    }
    return p.srgb ? GL_SRGB8_ALPHA8 : p.fp ? GL_RGBA16F : GL_RGBA8;
}

// A target at this size and format: made again (cleared to black) when either changed
void make_target(Target &t, int w, int h, GLenum fmt, bool mip, const std::string &what) {
    if (t.tex && t.w == w && t.h == h && t.fmt == fmt && t.mip == mip) return;
    if (!t.tex) {
        gl.glGenTextures(1, &t.tex);
        gl.glGenFramebuffers(1, &t.fbo);
    }
    gl.glActiveTexture(GL_TEXTURE0);
    gl.glBindTexture(GL_TEXTURE_2D, t.tex);
    gl.glTexImage2D(GL_TEXTURE_2D, 0, fmt, w, h, 0, GL_RGBA, fmt == GL_RGBA16F || fmt == GL_RGBA32F ? GL_FLOAT : GL_UNSIGNED_BYTE,
                    nullptr);
    if (mip) gl.glGenerateMipmap(GL_TEXTURE_2D);
    gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, mip ? 1000 : 0);
    gl.glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.tex, 0);
    if (gl.glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        fprintf(stderr, "picture: %s: a %dx%d target is not usable here\n", what.c_str(), w, h);
    gl.glDisable(GL_FRAMEBUFFER_SRGB);
    gl.glViewport(0, 0, w, h);
    gl.glClearColor(0, 0, 0, 0);   // a feedback's first frame reads black, as RetroArch's
    gl.glClear(GL_COLOR_BUFFER_BIT);
    t.w = w;
    t.h = h;
    t.fmt = fmt;
    t.mip = mip;
}

void Chain::target(Target &t, int i, int w, int h, GLenum fmt, bool mip) {
    if (t.tex && t.w == w && t.h == h && t.fmt == fmt && t.mip == mip) return;   // as it is: no name to build, every refresh
    make_target(t, w, h, fmt, mip, name + " pass " + std::to_string(i));
}

void Chain::draw(int w, int h, int x, int y, int vw, int vh, int win_w, int win_h, bool next, uint32_t frame, GLuint fbo) {
    m_vw = vw;
    m_vh = vh;
    int n = (int)m_passes.size();
    // a new frame: what each pass with feedback drew last becomes its output a frame ago (for a
    // refresh of the same frame, smooth motion's in-between pictures, it stays the frame before's)
    if (next)
        for (Pass &p : m_passes)
            if (p.feedback) std::swap(p.out, p.prev);
    // sizes, and targets for every pass but the last (the last too when its feedback is read: it
    // draws into its target, which is then copied to the window)
    for (int i = 0; i < n; i++) {
        Pass &p = m_passes[i];
        int sw = i ? m_passes[i - 1].w : w, sh = i ? m_passes[i - 1].h : h;
        auto axis = [](const std::string &t, float s, int src, int view) {
            float v = t == "absolute" ? s : t == "viewport" ? view * s : src * s;
            return std::max(1, (int)std::lround(v));
        };
        const bool last = i == n - 1;
        p.w = last ? vw : axis(p.type_x, p.scale_x, sw, vw);
        p.h = last ? vh : axis(p.type_y, p.scale_y, sh, vh);
        if (last && !p.feedback) break;
        const bool mip = !last && m_passes[i + 1].mipmap_input;
        const GLenum fmt = last ? GL_RGBA8 : target_format(p);   // the last: as the window has it
        target(p.out, i, p.w, p.h, fmt, mip);
        if (p.feedback) target(p.prev, i, p.w, p.h, fmt, mip);
    }
    if (g_pass_times && m_stamps.empty()) {
        m_stamps.resize(n + 1);
        gl.glGenQueries(n + 1, m_stamps.data());
        m_pass_ms.assign(n, 0.0);
    }
    if (g_pass_times) gl.glQueryCounter(m_stamps[0], GL_TIMESTAMP);
    for (int i = 0; i < n; i++) {
        Pass &p = m_passes[i];
        const bool to_window = i == n - 1 && !p.feedback;
        if (p.mipmap_input && i > 0) {
            gl.glActiveTexture(GL_TEXTURE0);
            gl.glBindTexture(GL_TEXTURE_2D, m_passes[i - 1].out.tex);
            gl.glGenerateMipmap(GL_TEXTURE_2D);
        }
        if (to_window) {
            gl.glBindFramebuffer(GL_FRAMEBUFFER, fbo);
            gl.glDisable(GL_FRAMEBUFFER_SRGB);
            gl.glViewport(0, 0, win_w, win_h);
            gl.glClearColor(0, 0, 0, 1);
            gl.glClear(GL_COLOR_BUFFER_BIT);
            gl.glViewport(x, win_h - y - vh, vw, vh);
        } else {
            gl.glBindFramebuffer(GL_FRAMEBUFFER, p.out.fbo);
            if (p.out.fmt == GL_SRGB8_ALPHA8) gl.glEnable(GL_FRAMEBUFFER_SRGB);
            else gl.glDisable(GL_FRAMEBUFFER_SRGB);
            gl.glViewport(0, 0, p.w, p.h);
        }
        gl.glUseProgram(p.prog);
        for (const SamplerUse &s : p.samplers) {
            GLuint tex = 0;
            if (s.src == S_ORIGINAL) tex = g_cur->ago(0).tex;
            else if (s.src == S_HISTORY) tex = g_cur->ago((size_t)s.idx).tex;
            else if (s.src == S_PASS) tex = m_passes[s.idx].out.tex;
            else if (s.src == S_FEEDBACK) tex = m_passes[s.idx].prev.tex;
            else if (s.idx >= 0) tex = m_luts[s.idx].tex;
            gl.glActiveTexture(GL_TEXTURE0 + s.unit);
            gl.glBindTexture(GL_TEXTURE_2D, tex);
            gl.glBindSampler(s.unit, s.idx >= 0 || s.src != S_LUT ? sampler_for(sampling_of(s.src, s.idx)) : 0);
        }
        const uint32_t fc = p.frame_count_mod > 0 ? frame % (uint32_t)p.frame_count_mod : frame;
        for (const Bind &b : p.binds) {
            float v4[16];
            int nf = 0;
            switch (b.kind) {
            case Bind::MVP: mvp(v4, to_window); nf = 16; break;
            case Bind::SIZE: {
                int sw = 0, sh = 0;
                size_of(b.src, b.idx, i, sw, sh);
                v4[0] = (float)sw; v4[1] = (float)sh; v4[2] = 1.0f / sw; v4[3] = 1.0f / sh;
                nf = 4;
                break;
            }
            case Bind::PARAM: v4[0] = m_params[b.idx].value; nf = 1; break;
            case Bind::FRAMECOUNT:
            case Bind::FRAMEDIR: {
                uint32_t u = b.kind == Bind::FRAMECOUNT ? fc : 1u;
                if (b.in_ubo) {
                    if (b.type == GL_FLOAT) { float f = (float)u; memcpy(&p.ubo_data[b.offset], &f, 4); }
                    else memcpy(&p.ubo_data[b.offset], &u, 4);
                } else if (b.type == GL_UNSIGNED_INT) gl.glUniform1ui(b.loc, u);
                else if (b.type == GL_INT) gl.glUniform1i(b.loc, (GLint)u);
                else gl.glUniform1f(b.loc, (float)u);
                continue;
            }
            }
            if (b.in_ubo) memcpy(&p.ubo_data[b.offset], v4, nf * 4);   // std140: mat4 = 4 vec4 columns
            else if (nf == 16) gl.glUniformMatrix4fv(b.loc, 1, GL_FALSE, v4);
            else if (nf == 4) gl.glUniform4f(b.loc, v4[0], v4[1], v4[2], v4[3]);
            else gl.glUniform1f(b.loc, v4[0]);
        }
        if (p.ubo) {
            gl.glBindBuffer(GL_UNIFORM_BUFFER, p.ubo);
            gl.glBufferSubData(GL_UNIFORM_BUFFER, 0, p.ubo_size, p.ubo_data.data());
            gl.glBindBufferBase(GL_UNIFORM_BUFFER, 0, p.ubo);
        }
        gl.glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        if (g_pass_times) gl.glQueryCounter(m_stamps[i + 1], GL_TIMESTAMP);
    }
    if (g_pass_times) {
        std::vector<GLuint64> t(n + 1);
        for (int i = 0; i <= n; i++) gl.glGetQueryObjectui64v(m_stamps[i], GL_QUERY_RESULT, &t[i]);
        if (++m_timed > 30)   // not the first frames: shader compilation, first allocations
            for (int i = 0; i < n; i++) m_pass_ms[i] += (t[i + 1] - t[i]) / 1e6;
    }
    for (int u = 0; u < 16; u++) gl.glBindSampler(u, 0);
    if (m_passes.back().feedback) {   // the last pass drew into its target: to the window, pixel for pixel
        gl.glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        gl.glDisable(GL_FRAMEBUFFER_SRGB);
        gl.glViewport(0, 0, win_w, win_h);
        gl.glClearColor(0, 0, 0, 1);
        gl.glClear(GL_COLOR_BUFFER_BIT);
        gl.glViewport(x, win_h - y - vh, vw, vh);
        gl.glUseProgram(g_plain);
        gl.glActiveTexture(GL_TEXTURE0);
        gl.glBindTexture(GL_TEXTURE_2D, m_passes.back().out.tex);
        gl.glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
}

const int NMODES = 4;
const char *const DIRS[NMODES] = {"", "crt-guest-advanced-fast", "crt-royale", "lola-retro"};

// GPU time per frame, per mode (timer queries, read a few frames late so nothing waits)
struct GpuTime {
    GLuint q[4] = {};
    int mode[4] = {};
    uint32_t issued = 0, read = 0;
    double sum_ms[NMODES + 1] = {}, max_ms[NMODES + 1] = {};   // [NMODES]: a refresh's beam pass alone
    uint64_t n[NMODES + 1] = {};
} g_gpu;

void gpu_collect(bool all) {
    while (g_gpu.read < g_gpu.issued) {
        GLuint q = g_gpu.q[g_gpu.read % 4];
        GLint ready = 0;
        if (!all) gl.glGetQueryObjectiv(q, GL_QUERY_RESULT_AVAILABLE, &ready);
        if (!all && !ready) return;
        GLuint64 ns = 0;
        gl.glGetQueryObjectui64v(q, GL_QUERY_RESULT, &ns);
        int m = g_gpu.mode[g_gpu.read % 4];
        double ms = ns / 1e6;
        if (g_gpu.n[m]++ > 30) {   // not the first frames: shader compilation, first allocations
            g_gpu.sum_ms[m] += ms;
            g_gpu.max_ms[m] = std::max(g_gpu.max_ms[m], ms);
        }
        g_gpu.read++;
    }
}
std::unique_ptr<Chain> g_chain[2][NMODES];
bool g_failed[NMODES] = {};

// The CRT beam simulator (set_beam): each window's two latest pictures, as the mode drew them at
// the viewport's size (`now` the latest); each refresh's beam pass draws the window from them
struct BeamKept {
    Target pic[2];
    int now = 0;
};
BeamKept g_kept[2];
bool g_beam = false;
Beam g_beam_cfg;
GLuint g_beam_prog = 0;
struct BeamUniforms {   // where the beam's program takes what changes from refresh to refresh (found when it is built)
    GLint phase = -1, frames_per_hz = -1, gamma = -1, gain = -1, scan = -1, tubes = -1;
} g_beam_at;
uint64_t g_beam_refreshes = 0;

const char *const PLAIN_VS = R"(#version 330
layout(location = 0) in vec4 Position;
layout(location = 1) in vec2 TexCoord;
out vec2 vTexCoord;
void main() { vTexCoord = TexCoord; gl_Position = vec4(2.0 * Position.x - 1.0, 1.0 - 2.0 * Position.y, 0.0, 1.0); }
)";
const char *const PLAIN_FS = R"(#version 330
in vec2 vTexCoord;
out vec4 FragColor;
uniform sampler2D Source;
void main() {
    ivec2 sz = textureSize(Source, 0);
    FragColor = vec4(texelFetch(Source, clamp(ivec2(vTexCoord * vec2(sz)), ivec2(0), sz - 1), 0).rgb, 1.0);
}
)";

// the overlay: its texels as they are (alpha included), times Alpha
const char *const OVERLAY_FS = R"(#version 330
in vec2 vTexCoord;
out vec4 FragColor;
uniform sampler2D Source;
uniform float Alpha;
void main() {
    ivec2 sz = textureSize(Source, 0);
    vec4 c = texelFetch(Source, clamp(ivec2(vTexCoord * vec2(sz)), ivec2(0), sz - 1), 0);
    FragColor = vec4(c.rgb, c.a * Alpha);
}
)";

void snap(int win_w, int win_h, uint32_t frame, int again = 0) {
    std::vector<uint8_t> px((size_t)win_w * win_h * 3);
    gl.glPixelStorei(GL_PACK_ALIGNMENT, 1);
    gl.glReadPixels(0, 0, win_w, win_h, GL_RGB, GL_UNSIGNED_BYTE, px.data());
    std::string path = g_snap_path;   // a range: the frame's number before the extension
    if (g_snap_last != g_snap_frame) {
        const size_t dot = path.rfind('.');
        path.insert(dot == std::string::npos ? path.size() : dot, "-" + std::to_string(frame) + (again ? "-" + std::to_string(again) : ""));
    }
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", win_w, win_h);
    for (int y = win_h - 1; y >= 0; y--) fwrite(&px[(size_t)y * win_w * 3], 1, (size_t)win_w * 3, f);
    fclose(f);
    fprintf(stderr, "picture: frame %u written to %s\n", frame, path.c_str());
}

}  // namespace

const char *mode_name(Mode m) {
    return m == Mode::light ? "light" : m == Mode::full ? "full" : m == Mode::lola ? "lola" : "off";
}

const char *mode_label(Mode m) {
    // (English for the log; the overlay shows them translated, host/statsview.cpp)
    return m == Mode::light  ? HK_N("overlay", "CRT light (crt-guest-advanced-fast)")
           : m == Mode::full ? HK_N("overlay", "CRT full (crt-royale)")
           : m == Mode::lola ? HK_N("overlay", "CRT analog (Lola Retro)")
                             : HK_N("overlay", "sharp pixels");
}

bool parse_mode(const std::string &s, Mode &m) {
    if (s == "off" || s == "sharp") m = Mode::off;
    else if (s == "light" || s == "crt") m = Mode::light;
    else if (s == "full" || s == "royale") m = Mode::full;
    else if (s == "lola" || s == "analog") m = Mode::lola;
    else return false;
    return true;
}

namespace {
void bg_open();   // the background preparing (below)
}  // namespace

bool init(const std::string &shaders_dir, const std::vector<std::string> &config_dirs) {
    if (!load_gl()) return false;
    g_shaders_dir = shaders_dir;
    g_config_dirs = config_dirs;
    g_plain = link(PLAIN_VS, PLAIN_FS, "sharp pixels");
    if (!g_plain) return false;
    gl.glUseProgram(g_plain);
    gl.glUniform1i(gl.glGetUniformLocation(g_plain, "Source"), 0);
    // the quad: Position (x, y, 0, 1) and TexCoord (x, y), x and y in 0..1
    static const float quad[] = {0, 0, 0, 1, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 1, 1};
    gl.glGenVertexArrays(1, &g_vao);
    gl.glBindVertexArray(g_vao);
    gl.glGenBuffers(1, &g_vbo);
    gl.glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    gl.glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
    gl.glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 6 * sizeof(float), nullptr);
    gl.glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void *)(4 * sizeof(float)));
    gl.glEnableVertexAttribArray(0);
    gl.glEnableVertexAttribArray(1);
    gl.glDisable(GL_BLEND);
    gl.glGenQueries(4, g_gpu.q);
    if (const char *e = getenv("HK_PICTURE_PASSES")) g_pass_times = *e && *e != '0';
    if (const char *e = getenv("HK_PICTURE_SNAP")) {
        char *end = nullptr;
        g_snap_frame = g_snap_last = (uint32_t)strtoul(e, &end, 10);
        if (end && *end == '-') g_snap_last = (uint32_t)strtoul(end + 1, nullptr, 10);
        if (const char *c = strchr(e, ',')) g_snap_path = c + 1;
    }
    if (const char *e = getenv("HK_WINDOW_SNAP"))
        if (const char *c = strchr(e, ',')) {
            for (const char *q = e; q < c;) {
                char *end = nullptr;
                g_wsnap_frames.push_back(strtoull(q, &end, 10));
                if (!end || end == q) break;
                q = *end == '+' ? end + 1 : c;
            }
            std::sort(g_wsnap_frames.rbegin(), g_wsnap_frames.rend());
            g_wsnap_many = g_wsnap_frames.size() > 1, g_wsnap_path = c + 1;
        }
    fprintf(stderr, "picture: OpenGL %s on %s\n", (const char *)gl.glGetString(GL_VERSION),
            (const char *)gl.glGetString(GL_RENDERER));
    bg_open();
    g_ok = true;
    return true;
}

bool set_beam(bool on, const Beam &b) {
    g_beam = on;
    g_beam_cfg = b;
    if (on && !g_beam_prog && g_ok) {
        g_beam_prog = link(BEAM_VS, BEAM_FS, "the CRT beam");
        if (g_beam_prog) {
            gl.glUseProgram(g_beam_prog);
            gl.glUniform1i(gl.glGetUniformLocation(g_beam_prog, "Now"), 0);
            gl.glUniform1i(gl.glGetUniformLocation(g_beam_prog, "Before"), 1);
            auto loc = [](const char *n) { return gl.glGetUniformLocation(g_beam_prog, n); };
            g_beam_at = {loc("Phase"), loc("FramesPerHz"), loc("Gamma"), loc("Gain"), loc("Scan"), loc("Tubes")};
        }
    }
    return !on || g_beam_prog;
}

void set_monitor(int khz) {
    if (khz == g_monitor_khz) return;
    g_monitor_khz = khz;
    for (auto &v : g_chain)   // the loaded presets read their settings again
        for (auto &c : v)
            if (c) c->read_params();
}

bool settings(Mode m, std::vector<Setting> &out) {
    out.clear();
    const auto &c = g_chain[0][(int)m];
    if (m == Mode::off || !c) return false;
    for (const Param &p : c->params())
        out.push_back({p.name, p.label.empty() ? p.name : p.label, p.value, p.saved, p.preset, p.min, p.max, p.step,
                       p.touched});
    return true;
}

void set_setting(Mode m, const std::string &name, float value) {
    for (auto &v : g_chain)   // both windows' (Keyboardmania's two monitors)
        if (const auto &c = v[(int)m])
            for (Param &p : c->params())
                if (p.name == name) p.value = value, p.touched = true;
}

unsigned settings_generation() { return g_settings_gen; }

bool save_settings(Mode m, bool this_game, std::string &message) {
    const auto &c = g_chain[0][(int)m];
    if (m == Mode::off || !c) return message = "No shader in use", false;
    if (g_config_dirs.empty())
        return message = "No settings folder: start the game from the launcher (or with --picture-config DIR)", false;
    // the file: all games' (the first settings folder) or the game's (the last); what it holds is
    // what differs from the files under it
    const size_t at = this_game ? g_config_dirs.size() - 1 : 0;
    const std::string path = g_config_dirs[at] + "/" + c->name + ".params";
    std::vector<Param> base = c->params();
    for (Param &p : base) p.saved = p.preset;
    for (size_t d = 0; d < at; d++)
        apply_params(g_config_dirs[d] + "/" + c->name + ".params", base, [](Param &p) -> float & { return p.saved; });
    bool ok = false;
    const auto old = read_keys(path, &ok);
    auto number = [](const std::string &t, float def) {
        char *end = nullptr;
        const float v = strtof(t.c_str(), &end);
        return end != t.c_str() ? v : def;
    };
    auto same = [](float a, float b) { return std::fabs(a - b) <= 1e-6f * std::max(1.0f, std::fabs(b)); };
    std::string out;
    char line[256];
    std::vector<std::string> known;
    for (size_t i = 0; i < base.size(); i++) {
        const Param &p = c->params()[i];
        known.push_back(p.name);
        const auto it = old.find(p.name);
        // changed here: its value; else as the file had it
        const float v = p.touched ? p.value : it != old.end() ? number(it->second, base[i].saved) : base[i].saved;
        if (same(v, base[i].saved)) continue;
        snprintf(line, sizeof line, "%s = %.8g\n", p.name.c_str(), v);
        out += line;
    }
    for (const auto &[k, v] : old)   // values for no setting of this shader stay as they are
        if (std::find(known.begin(), known.end(), k) == known.end()) out += k + " = " + v + "\n";
    std::error_code ec;
    if (out.empty()) std::filesystem::remove(path, ec);
    else {
        std::filesystem::create_directories(g_config_dirs[at], ec);
        std::ofstream f(path, std::ios::trunc);
        f << "# " << c->name << ", " << (this_game ? "this game" : "all games") << ": what differs from "
          << (this_game ? "all games" : "the defaults") << " (HIRAKU, F8 in the game)\n" << out;
        if (!f) return message = "Could not write " + path, false;
    }
    // saved for all games: the game's own file lets go of what was changed here, so it shows
    if (!this_game && g_config_dirs.size() > 1) {
        const std::string own = g_config_dirs.back() + "/" + c->name + ".params";
        bool had = false;
        auto keys = read_keys(own, &had);
        size_t n = keys.size();
        for (const Param &p : c->params())
            if (p.touched) keys.erase(p.name);
        if (had && keys.size() != n) {
            if (keys.empty()) std::filesystem::remove(own, ec);
            else {
                std::ofstream f(own, std::ios::trunc);
                f << "# " << c->name << ", this game: what differs from all games (HIRAKU, F8 in the game)\n";
                for (const auto &[k, v] : keys) f << k << " = " << v << "\n";
            }
        }
    }
    for (auto &v : g_chain)
        if (const auto &ch = v[(int)m]) {
            for (Param &p : ch->params()) p.touched = false;
            ch->read_params();
        }
    message = std::string("Saved for ") + (this_game ? "this game" : "all games");
    return true;
}

namespace {

// A preset made ready for a window (view): its settings read; the frames it reads before this one get
// the ring kept that long (the new places black until frames reach them), its order kept
void install(int view, int k, std::unique_ptr<Chain> c) {
    c->read_params();
    Frame &f = g_frames[view];
    if (f.ring.size() < c->history()) {
        std::vector<Image> ring;
        for (size_t a = 0; a < f.ring.size(); a++) ring.push_back(f.ago(a));
        ring.resize(c->history());
        f.ring = std::move(ring);
        f.head = 0;
    }
    g_chain[view][k] = std::move(c);
}

// The presets not in use made ready while the game runs, one at a time, in a thread with an OpenGL
// context of its own sharing the window's objects (its programs, textures and buffers): a frame never
// waits for the compiler, which on some drivers works in the thread that asks (a second, the first
// time). The context draws to a hidden window of its own. HK_PICTURE_PRELOAD=0: each preset made when
// it's chosen.
bool g_preload = true;
SDL_Window *g_bg_win = nullptr;
SDL_GLContext g_bg_ctx = nullptr;

struct Background {
    std::unique_ptr<Chain> chain;
    int view = 0, k = 0;
    std::thread thread;
    std::atomic<bool> done{false};
    bool ran = false;   // the context worked in the thread
    bool ok = false;
    uint64_t t0 = 0;
};
std::unique_ptr<Background> g_bg;

// The worker's context (init, the window's context current), else no background preparing
void bg_open() {
    if (const char *e = getenv("HK_PICTURE_PRELOAD")) g_preload = *e && *e != '0';
    if (!g_preload) return;
    SDL_Window *win = SDL_GL_GetCurrentWindow();
    SDL_GLContext ctx = SDL_GL_GetCurrentContext();
    g_bg_win = SDL_CreateWindow("", 16, 16, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 1);
    if (g_bg_win) g_bg_ctx = SDL_GL_CreateContext(g_bg_win);   // current here: given back below
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 0);
    if (g_bg_ctx) SDL_GL_MakeCurrent(nullptr, nullptr);
    SDL_GL_MakeCurrent(win, ctx);
    if (!g_bg_ctx) {
        fprintf(stderr, "picture: no second OpenGL context (%s): a shader is made when chosen, holding up the game\n",
                SDL_GetError());
        if (g_bg_win) SDL_DestroyWindow(g_bg_win);
        g_bg_win = nullptr;
        g_preload = false;
    }
}

void bg_start(int view, int k) {
    g_bg = std::make_unique<Background>();
    Background &b = *g_bg;
    b.chain = std::make_unique<Chain>();
    b.chain->name = DIRS[k];
    b.view = view;
    b.k = k;
    b.t0 = SDL_GetTicksNS();
    b.thread = std::thread([&b, dir = g_shaders_dir + "/" + DIRS[k]] {
        if (SDL_GL_MakeCurrent(g_bg_win, g_bg_ctx)) {
            b.ran = true;
            b.ok = b.chain->load(dir);
            if (!b.ok) b.chain.reset();   // its objects let go of in this context
            gl.glFinish();                // all of it done before the window's context uses it
            SDL_GL_MakeCurrent(nullptr, nullptr);
        } else {
            fprintf(stderr, "picture: the background's OpenGL context won't work in its thread (%s): a shader is made "
                            "when chosen, holding up the game\n", SDL_GetError());
        }
        b.done.store(true, std::memory_order_release);
    });
}

// The background's join, its preset handed over (or the mode marked as failed; or, the context not
// working there, nothing and no more background preparing); in the window's context
std::unique_ptr<Chain> bg_take(bool &ok) {
    g_bg->thread.join();
    ok = g_bg->ok;
    auto c = std::move(g_bg->chain);
    if (!g_bg->ran) g_preload = false;
    else if (!ok) g_failed[g_bg->k] = true;
    g_bg.reset();
    return ok ? std::move(c) : nullptr;
}

// Once a draw: the next preset started, or the one made handed over
void bg_step() {
    if (!g_preload) return;
    if (!g_bg) {
        for (int v = 0; v < 2; v++) {
            if (!g_frames[v].count) continue;   // a window that hasn't drawn yet
            for (int k = 1; k < NMODES; k++)
                if (!g_chain[v][k] && !g_failed[k]) return bg_start(v, k);
        }
        return;
    }
    if (!g_bg->done.load(std::memory_order_acquire)) return;
    const int view = g_bg->view, k = g_bg->k;
    const double ms = (SDL_GetTicksNS() - g_bg->t0) / 1e6;
    bool ok;
    auto c = bg_take(ok);
    if (!ok && g_failed[k]) {
        fprintf(stderr, "picture: no %s here: sharp pixels when it's chosen\n", mode_label((Mode)k));
        return;
    }
    if (!c) return;
    fprintf(stderr, "picture: %s ready, made in the background (%.0f ms)\n", mode_label((Mode)k), ms);
    install(view, k, std::move(c));
}

void bg_close() {
    if (g_bg) {
        g_bg->thread.join();
        g_bg.reset();
    }
    if (g_bg_ctx) SDL_GL_DestroyContext(g_bg_ctx);
    if (g_bg_win) SDL_DestroyWindow(g_bg_win);
    g_bg_ctx = nullptr;
    g_bg_win = nullptr;
}

}  // namespace

bool prepare(Mode m) {
    int k = (int)m;
    if (m == Mode::off || g_chain[g_view][k]) return true;
    if (g_failed[k] || !g_ok) return false;
    uint64_t t0 = SDL_GetTicksNS();
    std::unique_ptr<Chain> c;
    bool ok = false;
    const char *how = "";
    if (g_bg && g_bg->view == g_view && g_bg->k == k) {   // being made in the background: waited for
        c = bg_take(ok);
        if (c) how = ", the rest of its making in the background waited for";
    }
    if (!c && !g_failed[k]) {
        c = std::make_unique<Chain>();
        c->name = DIRS[k];
        ok = c->load(g_shaders_dir + "/" + DIRS[k]);
    }
    if (!ok) {
        fprintf(stderr, "picture: no %s here: sharp pixels instead\n", mode_label(m));
        g_failed[k] = true;
        return false;
    }
    fprintf(stderr, "picture: %s ready (%.0f ms%s)\n", mode_label(m), (SDL_GetTicksNS() - t0) / 1e6, how);
    install(g_view, k, std::move(c));
    return true;
}

// set_gpu_frame's
static const uint32_t *g_gpu_key = nullptr;
static int g_gpu_w = 0, g_gpu_h = 0;
static bool (*g_gpu_copy)(unsigned dst, int w, int h) = nullptr;

Mode draw(const uint32_t *rgb, int w, int h, int x, int y, int vw, int vh, int win_w, int win_h, Mode m, int view,
          uint64_t frame, double beam_phase, double frames_per_hz) {
    if (!g_ok || w <= 0 || h <= 0 || vw <= 0 || vh <= 0) return Mode::off;
    g_view = view & 1;
    g_cur = &g_frames[g_view];
    bg_step();
    // a new frame turns the ring (its oldest picture's texture takes this one); the same frame
    // again replaces its picture only
    const bool next = frame == UINT64_MAX || frame != g_cur->number;
    g_cur->number = frame;
    if (next) {
        g_cur->head = (g_cur->head + g_cur->ring.size() - 1) % g_cur->ring.size();
        g_cur->count++;
    }
    const uint32_t frame_count = (uint32_t)(frame == UINT64_MAX ? g_cur->count - 1 : frame);
    // the beam: a new frame's picture is drawn and kept; a refresh of the same frame is the beam
    // pass over the kept ones only
    const bool beam = g_beam && g_beam_prog && beam_phase >= 0 && frames_per_hz > 0;
    const bool picture = !beam || next;
    Image &img = g_cur->ago(0);
    gl.glActiveTexture(GL_TEXTURE0);
    if (!picture) {
    } else if (!img.tex || w != img.w || h != img.h) {
        if (!img.tex) gl.glGenTextures(1, &img.tex);
        gl.glBindTexture(GL_TEXTURE_2D, img.tex);
        gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GL_ONE);   // XRGB: the X byte is not alpha
        gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, nullptr);
        img.w = w;
        img.h = h;
    }
    // (the picture handed over on the GPU: copied on the card into the same texture, else the pixels)
    if (picture && !(g_gpu_key && rgb == g_gpu_key && w == g_gpu_w && h == g_gpu_h && g_gpu_copy(img.tex, w, h))) {
        gl.glBindTexture(GL_TEXTURE_2D, img.tex);
        gl.glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        gl.glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, rgb);
    }

    if (!prepare(m)) m = Mode::off;
    int k = (int)m;
    gpu_collect(false);
    bool timed = g_gpu.issued - g_gpu.read < 4;
    if (timed) {
        g_gpu.mode[g_gpu.issued % 4] = picture ? k : NMODES;
        gl.glBeginQuery(GL_TIME_ELAPSED, g_gpu.q[g_gpu.issued % 4]);
    }

    // where the picture goes: the window, or (the beam) the kept picture it turns over to
    GLuint fbo = g_window_fbo;
    int px = x, py = y, pw = win_w, ph = win_h;
    BeamKept &kept = g_kept[g_view];
    if (beam) {
        if (next) kept.now ^= 1;
        for (Target &t : kept.pic) make_target(t, vw, vh, GL_RGBA8, false, "the beam's pictures");
        fbo = kept.pic[kept.now].fbo;
        px = py = 0, pw = vw, ph = vh;
    }
    if (picture && m == Mode::off) {
        gl.glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        gl.glDisable(GL_FRAMEBUFFER_SRGB);
        gl.glViewport(0, 0, pw, ph);
        gl.glClearColor(0, 0, 0, 1);
        gl.glClear(GL_COLOR_BUFFER_BIT);
        gl.glViewport(px, ph - py - vh, vw, vh);
        gl.glActiveTexture(GL_TEXTURE0);
        gl.glBindTexture(GL_TEXTURE_2D, img.tex);
        gl.glUseProgram(g_plain);
        gl.glBindSampler(0, 0);
        gl.glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    } else if (picture) {
        if (g_draws % 30 == 0) g_chain[g_view][k]->check_params();
        g_chain[g_view][k]->draw(w, h, px, py, vw, vh, pw, ph, next, frame_count, fbo);
    }
    if (beam) {   // this refresh: the beam's pass over the two latest pictures, into the window
        gl.glBindFramebuffer(GL_FRAMEBUFFER, g_window_fbo);
        gl.glDisable(GL_FRAMEBUFFER_SRGB);
        gl.glViewport(0, 0, win_w, win_h);
        gl.glClearColor(0, 0, 0, 1);
        gl.glClear(GL_COLOR_BUFFER_BIT);
        gl.glViewport(x, win_h - y - vh, vw, vh);
        gl.glUseProgram(g_beam_prog);
        const GLuint nearest = sampler_for({false, false, GL_CLAMP_TO_EDGE});
        for (int u = 0; u < 2; u++) {
            gl.glActiveTexture(GL_TEXTURE0 + u);
            gl.glBindTexture(GL_TEXTURE_2D, kept.pic[u ? kept.now ^ 1 : kept.now].tex);
            gl.glBindSampler(u, nearest);
        }
        gl.glUniform1f(g_beam_at.phase, (float)std::clamp(beam_phase, 0.0, 0.99999));
        gl.glUniform1f(g_beam_at.frames_per_hz, (float)frames_per_hz);
        gl.glUniform1f(g_beam_at.gamma, g_beam_cfg.gamma);
        gl.glUniform1f(g_beam_at.gain, g_beam_cfg.gain);
        gl.glUniform1i(g_beam_at.scan, g_beam_cfg.sideways ? 3 : 1);
        gl.glUniform1f(g_beam_at.tubes, (float)std::max(1, g_beam_cfg.tubes));
        gl.glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        for (int u = 0; u < 2; u++) gl.glBindSampler(u, 0);
        gl.glActiveTexture(GL_TEXTURE0);
        g_beam_refreshes++;
    }
    if (timed) {
        gl.glEndQuery(GL_TIME_ELAPSED);
        g_gpu.issued++;
    }
    // the game's frame (the first draw of it), else the draws counted
    const uint64_t at = frame == UINT64_MAX ? g_draws : frame;
    static uint64_t again = 0;   // a range's refreshes of a frame after its first: FILE-<frame>-<n>.ppm
    again = next ? 0 : again + 1;
    if (at >= g_snap_frame && at <= g_snap_last && !g_snap_path.empty() && (next || g_snap_last != g_snap_frame))
        snap(win_w, win_h, (uint32_t)at, (int)again);
    g_draws++;
    return m;
}

void set_window_fbo(unsigned fbo) { g_window_fbo = fbo; }
void set_gpu_frame(const uint32_t *key, int w, int h, bool (*copy)(unsigned dst, int w, int h)) {
    g_gpu_key = copy ? key : nullptr, g_gpu_w = w, g_gpu_h = h, g_gpu_copy = copy;
}

// An overlay's texture's settings (each the same: a kept piece shows as the one texture did)
static void overlay_texture(GLuint tex) {
    gl.glBindTexture(GL_TEXTURE_2D, tex);
    gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    // (a box drawn at the screen's size, host/uibox.h, may be shown smaller: smoothly)
    gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
}
static GLint g_over_alpha = -1;   // its Alpha's place
static bool overlay_ready() {
    if (g_over) return true;
    g_over = link(PLAIN_VS, OVERLAY_FS, "overlay");
    if (!g_over) return false;
    gl.glUseProgram(g_over);
    gl.glUniform1i(gl.glGetUniformLocation(g_over, "Source"), 0);
    g_over_alpha = gl.glGetUniformLocation(g_over, "Alpha");
    gl.glGenTextures(1, &g_over_tex);
    overlay_texture(g_over_tex);
    return true;
}
static void overlay_draw(GLuint tex, int x, int y, int dw, int dh, float alpha, int win_w, int win_h);

void overlay(const uint32_t *argb, int w, int h, int x, int y, int dw, int dh, float alpha, int win_w, int win_h) {
    if (!g_ok || w <= 0 || h <= 0 || !overlay_ready()) return;
    gl.glActiveTexture(GL_TEXTURE0);
    gl.glBindTexture(GL_TEXTURE_2D, g_over_tex);
    gl.glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, argb);
    overlay_draw(g_over_tex, x, y, dw, dh, alpha, win_w, win_h);
}

// The mods' pieces' kept textures: by key, with the pixels they were made from (the same pixels
// again, the same texture; checked whole, not by the key alone), let go two frames after their last use
struct KeptPiece {
    GLuint tex = 0;
    std::shared_ptr<const std::vector<uint32_t>> px;
    int w = 0, h = 0;
    uint64_t used = 0;
};
static std::unordered_map<uint64_t, KeptPiece> g_pieces;
static uint64_t g_piece_frame = 0;
// HK_MOD_KEEP=0: every piece's pixels sent each time it's drawn, as before (to compare)
static const bool g_keep_pieces = !getenv("HK_MOD_KEEP") || strcmp(getenv("HK_MOD_KEEP"), "0") != 0;
constexpr size_t MOST_KEPT = 2048;   // textures kept at most; past them a piece is sent each time

bool overlay_piece(uint64_t key, const std::shared_ptr<const std::vector<uint32_t>> &px, int w, int h, int x, int y, int dw, int dh,
                   int win_w, int win_h) {
    if (!g_ok || w <= 0 || h <= 0 || !px || px->size() != (size_t)w * h || !overlay_ready()) return false;
    auto it = key && g_keep_pieces ? g_pieces.find(key) : g_pieces.end();
    if (it == g_pieces.end() && key && g_keep_pieces && g_pieces.size() < MOST_KEPT) it = g_pieces.emplace(key, KeptPiece{}).first;
    if (it == g_pieces.end()) {
        overlay(px->data(), w, h, x, y, dw, dh, 1.0f, win_w, win_h);
        return true;
    }
    KeptPiece &k = it->second;
    k.used = g_piece_frame;
    gl.glActiveTexture(GL_TEXTURE0);
    bool sent = false;
    if (!k.tex) {
        gl.glGenTextures(1, &k.tex);
        overlay_texture(k.tex);
    } else {
        gl.glBindTexture(GL_TEXTURE_2D, k.tex);
    }
    if (!piece_unchanged(k.px, k.w, k.h, px, w, h)) {   // (other pixels under the key: sent)
        gl.glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        if (k.px && k.w == w && k.h == h) gl.glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, px->data());
        else gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, px->data());
        k.w = w, k.h = h;
        sent = true;
    }
    k.px = px;
    overlay_draw(k.tex, x, y, dw, dh, 1.0f, win_w, win_h);
    return sent;
}

void pieces_frame() {
    g_piece_frame++;
    for (auto it = g_pieces.begin(); it != g_pieces.end();) {
        if (it->second.used + 2 < g_piece_frame) {
            if (it->second.tex) gl.glDeleteTextures(1, &it->second.tex);
            it = g_pieces.erase(it);
        } else {
            ++it;
        }
    }
}
size_t pieces_kept() { return g_pieces.size(); }

static void overlay_draw(GLuint tex, int x, int y, int dw, int dh, float alpha, int win_w, int win_h) {
    (void)tex;   // (bound by the caller)
    gl.glBindFramebuffer(GL_FRAMEBUFFER, g_window_fbo);
    gl.glDisable(GL_FRAMEBUFFER_SRGB);
    gl.glViewport(x, win_h - y - dh, dw, dh);
    gl.glUseProgram(g_over);
    gl.glUniform1f(g_over_alpha, alpha);
    gl.glBindSampler(0, 0);
    gl.glBindVertexArray(g_vao);
    gl.glEnable(GL_BLEND);
    gl.glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    gl.glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    gl.glDisable(GL_BLEND);
    gl.glViewport(0, 0, win_w, win_h);
}

void after_overlays(int win_w, int win_h, uint64_t frame) {
    if (!g_ok || g_wsnap_frames.empty() || frame < g_wsnap_frames.back() || g_wsnap_path.empty()) return;
    while (g_wsnap_frames.size() > 1 && frame >= g_wsnap_frames[g_wsnap_frames.size() - 2]) g_wsnap_frames.pop_back();   // (missed ones: the latest)
    g_wsnap_frames.pop_back();
    std::string path = g_wsnap_path;
    if (g_wsnap_many) {
        const size_t dot = path.rfind('.'), slash = path.find_last_of("/\\");
        const std::string tag = "-" + std::to_string(frame);
        if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) path.insert(dot, tag);
        else path += tag;
    }
    std::vector<uint8_t> px((size_t)win_w * win_h * 3);
    gl.glBindFramebuffer(GL_FRAMEBUFFER, g_window_fbo);
    gl.glPixelStorei(GL_PACK_ALIGNMENT, 1);
    gl.glReadPixels(0, 0, win_w, win_h, GL_RGB, GL_UNSIGNED_BYTE, px.data());
    if (FILE *f = fopen(path.c_str(), "wb")) {
        fprintf(f, "P6\n%d %d\n255\n", win_w, win_h);
        for (int y = win_h - 1; y >= 0; y--) fwrite(&px[(size_t)y * win_w * 3], 1, (size_t)win_w * 3, f);
        fclose(f);
        fprintf(stderr, "picture: the window at frame %llu written to %s\n", (unsigned long long)frame, path.c_str());
    }
}

void shutdown() {
    if (!g_ok) return;
    bg_close();
    gpu_collect(true);
    for (int m = 0; m <= NMODES; m++)
        if (g_gpu.n[m] > 31)
            fprintf(stderr, "picture: %s: GPU %.2f ms per %s (worst %.2f) over %llu\n",
                    m == NMODES ? "the CRT beam's pass alone" : mode_label((Mode)m), g_gpu.sum_ms[m] / (g_gpu.n[m] - 31),
                    m == NMODES ? "refresh" : "frame", g_gpu.max_ms[m], (unsigned long long)g_gpu.n[m]);
    if (g_beam_refreshes) fprintf(stderr, "picture: CRT beam: %llu refreshes drawn\n", (unsigned long long)g_beam_refreshes);
    for (BeamKept &b : g_kept) {
        for (Target &t : b.pic) {
            if (t.tex) gl.glDeleteTextures(1, &t.tex);
            if (t.fbo) gl.glDeleteFramebuffers(1, &t.fbo);
        }
        b = BeamKept();
    }
    if (g_beam_prog) gl.glDeleteProgram(g_beam_prog);
    g_beam_prog = 0;
    gl.glDeleteQueries(4, g_gpu.q);
    g_gpu = GpuTime();
    g_beam_refreshes = 0;
    for (auto &v : g_chain)
        for (auto &c : v) c.reset();
    if (g_plain) gl.glDeleteProgram(g_plain);
    if (g_over) gl.glDeleteProgram(g_over);
    if (g_over_tex) gl.glDeleteTextures(1, &g_over_tex);
    for (auto &kv : g_pieces)
        if (kv.second.tex) gl.glDeleteTextures(1, &kv.second.tex);
    g_pieces.clear();
    for (Frame &f : g_frames) {
        for (Image &im : f.ring)
            if (im.tex) gl.glDeleteTextures(1, &im.tex);
        f = Frame();
    }
    if (g_vbo) gl.glDeleteBuffers(1, &g_vbo);
    if (g_vao) gl.glDeleteVertexArrays(1, &g_vao);
    g_ok = false;
}

}  // namespace hk::host::picture
