#include "game_cmd_file.h"
#include <monkey_dust/scripting/lua_system.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <time.h>
extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

namespace {

constexpr const char* kDir        = "tmp_/game_cmd";
constexpr const char* kSeqPath    = "tmp_/game_cmd/cmd.seq";
constexpr const char* kCmdPath    = "tmp_/game_cmd/cmd.lua";
constexpr const char* kResultTmp  = "tmp_/game_cmd/result.json.tmp";
constexpr const char* kResultPath = "tmp_/game_cmd/result.json";

// When this process started: a command file written before it was meant for an earlier game.
const timespec s_born = [] { timespec t{}; clock_gettime(CLOCK_REALTIME, &t); return t; }();

bool WrittenBeforeUs(const char* path) {
    struct stat st{};
    if (stat(path, &st) != 0) return false;
    return st.st_mtim.tv_sec < s_born.tv_sec || (st.st_mtim.tv_sec == s_born.tv_sec && st.st_mtim.tv_nsec < s_born.tv_nsec);
}

// Reads a small integer from a text file. Returns 0 if the file doesn't
// exist or is empty (0 is never a valid sender-assigned seq — senders start
// at 1 — so "not present" and "seq 0" are indistinguishable, and both mean
// "no command yet"). Mirrors tools/editor/editor_cmd_file.cpp's ReadSeqFile.
long ReadSeqFile(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    long v = 0;
    if (fscanf(f, "%ld", &v) != 1) v = 0;
    fclose(f);
    return v;
}

GameLink s_link;
char s_reply[16384];

int L_link_serve(lua_State*) { s_link.serve = true; return 0; }
int L_link_stop(lua_State*) { s_link.stop = true; return 0; }
int L_step(lua_State* L) {
    const lua_Integer n = luaL_optinteger(L, 1, 1);
    if (n > 0) s_link.steps += static_cast<long>(n);
    return 0;
}
int L_link_reply(lua_State* L) {
    s_reply[0] = '\0';
    if (!lua_isnoneornil(L, 1)) {
        snprintf(s_reply, sizeof(s_reply), "%s", luaL_tolstring(L, 1, nullptr));
        lua_pop(L, 1);
    }
    return 0;
}

// `text` as the inside of a JSON string; cut to fit.
void JsonEscape(const char* text, char* out, size_t size) {
    size_t n = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(text); *p && n + 7 < size; ++p) {
        if (*p == '"' || *p == '\\') { out[n++] = '\\'; out[n++] = static_cast<char>(*p); }
        else if (*p == '\n') { out[n++] = '\\'; out[n++] = 'n'; }
        else if (*p < 0x20) n += static_cast<size_t>(snprintf(out + n, size - n, "\\u%04x", *p));
        else out[n++] = static_cast<char>(*p);
    }
    out[n] = '\0';
}

} // namespace

GameLink& GameCmdFile_Link() { return s_link; }

void GameCmdFile_RegisterLink() {
    LuaSystem& sys = LuaSystem::Get();
    sys.RegisterNamespaceFunction("link_serve", L_link_serve);
    sys.RegisterNamespaceFunction("link_stop", L_link_stop);
    sys.RegisterNamespaceFunction("step", L_step);
    sys.RegisterNamespaceFunction("link_reply", L_link_reply);
}

void GameCmdFile_Poll() {
    static bool s_dir_ready = false;
    static long s_last_seq  = 0;
    static char s_cmd_buf[1 << 20]; // 1MB cap, no heap — mirrors editor_cmd_file.cpp

    if (!s_dir_ready) {
        char mkdir_cmd[64];
        snprintf(mkdir_cmd, sizeof(mkdir_cmd), "mkdir -p %s", kDir);
        system(mkdir_cmd);
        s_dir_ready = true;
        GameCmdFile_RegisterLink();   // a normally launched game reads commands too, and they reply through it
        const long old = ReadSeqFile(kSeqPath);   // a left-over command (a driven run's last «press Esc») must not reach this game
        if (old > 0 && WrittenBeforeUs(kSeqPath)) {
            s_last_seq = old;
            fprintf(stderr, "[cmd] command %ld in %s was written before this game started: ignored\n", old, kDir);
        }
    }

    long seq = ReadSeqFile(kSeqPath);
    if (seq <= s_last_seq) return;

    FILE* cf = fopen(kCmdPath, "rb");
    if (!cf) { s_last_seq = seq; return; } // seq bumped but cmd.lua missing/not-yet-visible — skip this seq, don't retry it forever
    fseek(cf, 0, SEEK_END);
    long sz = ftell(cf);
    fseek(cf, 0, SEEK_SET);
    if (sz <= 0 || sz >= (long)sizeof(s_cmd_buf)) {
        fclose(cf);
        s_last_seq = seq;
        return;
    }
    size_t nread = fread(s_cmd_buf, 1, (size_t)sz, cf);
    s_cmd_buf[nread] = '\0';
    fclose(cf);

    fprintf(stderr, "[cmd] command %ld from %s: %.80s\n", seq, kDir, s_cmd_buf);
    char err[400] = {};
    // The chunk runs inside a function so that what it returns reaches md.link_reply.
    static char s_wrapped[(1 << 20) + 128];
    snprintf(s_wrapped, sizeof(s_wrapped), "md.link_reply((function() %s\nend)())", s_cmd_buf);
    s_reply[0] = '\0';
    bool ok = LuaSystem::Get().Exec(s_wrapped, err, sizeof(err));
    s_last_seq = seq;

    // Hand-formatted JSON (CLAUDE.md: no external JSON library): a fixed 5-field object.
    static char s_err_json[2500];
    static char s_value_json[2 * sizeof(s_reply)];
    JsonEscape(err, s_err_json, sizeof(s_err_json));
    JsonEscape(s_reply, s_value_json, sizeof(s_value_json));

    FILE* rf = fopen(kResultTmp, "wb");
    if (rf) {
        fprintf(rf, "{\"seq\":%ld,\"ok\":%s,\"tick\":%ld,\"error\":\"%s\",\"value\":\"%s\"}\n", seq, ok ? "true" : "false", s_link.tick, s_err_json, s_value_json);
        fclose(rf);
        rename(kResultTmp, kResultPath);
    }
}
