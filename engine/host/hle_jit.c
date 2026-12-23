// nn::jit: the Switch's JIT service (jitsrv). On Horizon the game hands it a plugin NRO and memory of its own; the service loads the plugin in its own process and,
// at each GenerateCode, has it write code into a view of that memory that the game runs from.
// Super Mario 64 in Super Mario 3D All-Stars (010049900F546001) is the first game here to import it (main+0x28c0): its N64 code ships translated ahead of time in an NRO
// (romfs nro/05_UNSMJ3.002.nro), and it sets up a JIT environment at boot with EmuSystemJITPlugin.nro and EmuAppNX64.nrr, which it reads itself, and 0x18400000 bytes of
// its own memory (0x18000000 of code, 0x200000 of data). Its wrappers ask GenerateCode for commands 1 to 4 and run the code at the info's first field (the code's address)
// plus the returned range's offset. It does not check GenerateCode's result: without code its command 3 table stays empty and a loop over it runs off main's bss
// (main+0x70f0c, a write fault 0.4 s in). With the host as the service it plays (AYN Odin 3, Turnip, 2026-12-23): 14 MB of code at boot (command 3), then a few hundred
// bytes per command 4 as play reaches new N64 code.
//
// The host is the service. The plugin is one of the pack's NROs (rewritten like any other, found by the SHA-256 of the image the game passes, as ro::LoadModule finds one),
// loaded in this process and called on the game's thread. Its interface, read from EmuSystemJITPlugin.nro (40 KB, no imports, no svc, no thread registers) and checked by
// running it under an emulator with the game's arguments:
// - nnjitpluginResolveBasicSymbols(resolve): resolve(name) for PanicForPlugin, memcpy, memmove, memset, nn::diag::detail::AbortImpl, nn::detail::UnexpectedDefaultImpl;
// - nnjitpluginSetupDiagnostics(1, &resolve) asks for nn::diag::detail::VLogImpl, which it never calls: not called here;
// - nnjitpluginConfigure(cfg), nnjitpluginOnPrepared(cfg): nothing this plugin keeps;
// - nnjitpluginControl(u32 *ret, cfg, cmd, in, in_size, out, out_size): command 0 copies the game's 0xeb0-byte table (the addresses of its runtime helpers, which the code calls)
//   into the plugin's state;
// - nnjitpluginGenerateCode(u32 *ret, CodeRange *code, CodeRange *data, cfg, cmd, in, in_size, const CodeRange *code_free, const CodeRange *data_free, user, user_size, out,
//   out_size): the game's own arguments after ret and cfg. The plugin builds code in its state, copies it to cfg+0x30 + code_free->offset and returns that range; *ret 0 = made.
// cfg, as the plugin reads it: +0x00 the code's address as the game runs it (branches and absolute addresses are made for it), +0x20 the plugin's state (it uses up to
// +0x160ef8: the environment's data memory), +0x30 a writable view of the code memory (where it copies the code).
// The code memory becomes a memfd mapped read-execute at the game's address, with a second read-write view for the plugin, so no page is writable and executable at once.
// The generated code uses x0, x1, x8-x10, x27 and x28 and branches or calls only within itself and to the helpers of the game's table: no x18, svc or system register (seen in the
// emulator for commands 1, 2 and 4 on loads, stores, ALU, FPU, coprocessor moves, branches and jumps); jit_scan checks each range for those on the device all the same.
#include "hle.h"
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif

typedef struct { uint64_t offset, size; } jit_range;   // nn::jit::CodeRange, as main's wrappers read it (offset first)
typedef struct { uint64_t code, data, code_size, data_size; } jit_info;   // nn::jit::JitEnvironmentInfo: main reads only the first field (returned in x8; its callers keep 32 bytes for it)
typedef struct { uint64_t code, code_size, r10, r18, state, state_size, code_rw, code_rw_size; } jit_cfg;   // what the plugin's functions are given (cfg above)

typedef void (*fn_resolve)(void *(*resolve)(const char *));
typedef void (*fn_cfg)(const jit_cfg *);
typedef uint32_t (*fn_control)(uint32_t *ret, const jit_cfg *, uint64_t cmd, const void *in, uint64_t in_size, void *out, uint64_t out_size);
typedef uint32_t (*fn_gen)(uint32_t *ret, jit_range *code, jit_range *data, const jit_cfg *, uint64_t cmd, const void *in, uint64_t in_size, const jit_range *code_free,
                           const jit_range *data_free, const void *user, uint64_t user_size, void *out, uint64_t out_size);

static struct {
    void *mem; uint64_t size, code_size, data_size; const void *nrr, *nro; uint64_t nrr_size, nro_size; int made;
    module_t *plugin; fn_control control; fn_gen gen;
    jit_cfg cfg; uint8_t *rw; int fd; int ready;   // ready: the plugin is loaded and the code memory has its two views
} g_jit = { .fd = -1 };
static pthread_mutex_t g_jit_mu = PTHREAD_MUTEX_INITIALIZER;
static unsigned g_jit_logged[8];   // GenerateCode lines logged per command (the first few of each, then powers of two)
static uint64_t g_jit_bytes;       // code made so far

static void jit_hex(char *out, size_t n, const void *p, size_t len) {
    size_t o = 0; const uint8_t *b = p;
    for (size_t i = 0; b && i < len && o + 3 < n; i++) o += (size_t)snprintf(out + o, n - o, "%02x", b[i]);
    if (n) out[o < n ? o : n - 1] = 0;
}

// The plugin's basic symbols: memory functions are the host's; its failure paths stop the game with their message, as they abort on the console
static void jit_panic(const char *msg) { LOG("[RED] jit plugin: PanicForPlugin: %s", msg ? msg : "(null)"); abort(); }
static void jit_abort(const char *a, const char *b, const char *c, int line) {
    LOG("[RED] jit plugin: nn::diag::detail::AbortImpl %s %s %s line %d", a ? a : "", b ? b : "", c ? c : "", line); abort();
}
static void jit_unexpected(const char *a, const char *b, int line) { LOG("[RED] jit plugin: nn::detail::UnexpectedDefaultImpl %s %s line %d", a ? a : "", b ? b : "", line); abort(); }
static void *jit_resolve(const char *name) {
    void *p = !name ? NULL : !strcmp(name, "memcpy") ? (void *)memcpy : !strcmp(name, "memmove") ? (void *)memmove : !strcmp(name, "memset") ? (void *)memset
            : !strcmp(name, "PanicForPlugin") ? (void *)jit_panic : !strcmp(name, "_ZN2nn4diag6detail9AbortImplEPKcS3_S3_i") ? (void *)jit_abort
            : !strcmp(name, "_ZN2nn6detail21UnexpectedDefaultImplEPKcS2_i") ? (void *)jit_unexpected : NULL;
    if (!p) LOG("[RED] jit plugin asks for %s: the host has no such symbol for it (NULL)", name ? name : "(null)");
    return p;
}

// The code memory's two views: the game's pages at mem become a memfd mapped read-execute there, and a read-write view of the same memfd elsewhere. Returns the writable view.
// What the game had in those pages is dropped: it handed the memory over to the service, as on the console
static uint8_t *jit_views(void *mem, uint64_t size) {
#ifdef __linux__
    uint64_t pg = (uint64_t)getpagesize();
    if (((uintptr_t)mem | size) & (pg - 1)) { LOG("[RED] jit: code memory %p +%#llx is not page-aligned", mem, (unsigned long long)size); return NULL; }
    int fd = (int)syscall(SYS_memfd_create, "nxnative jit code", 1u /* MFD_CLOEXEC */);
    if (fd < 0) { LOG("[RED] jit: memfd_create errno %d", errno); return NULL; }
    if (ftruncate(fd, (off_t)size)) { LOG("[RED] jit: memfd of %#llx bytes: errno %d", (unsigned long long)size, errno); close(fd); return NULL; }
    void *rw = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (rw == MAP_FAILED) { LOG("[RED] jit: writable view errno %d", errno); close(fd); return NULL; }
    void *rx = mmap(mem, size, PROT_READ | PROT_EXEC, MAP_SHARED | MAP_FIXED, fd, 0);
    if (rx != mem) {
        LOG("[RED] jit: executable view at %p errno %d", mem, errno);
        // the game's pages may be gone already: put ordinary memory back
        if (mmap(mem, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == mem) plat_mem_name_guest(mem, size);
        munmap(rw, size); close(fd); return NULL;
    }
    g_jit.fd = fd;
    return rw;
#else
    (void)mem; (void)size;
    LOG("[RED] jit: no executable code memory on this platform");
    return NULL;
#endif
}
static void jit_views_drop(void) {
#ifdef __linux__
    if (!g_jit.rw) return;
    munmap(g_jit.rw, g_jit.code_size); g_jit.rw = NULL;
    if (mmap(g_jit.mem, g_jit.code_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == g_jit.mem) plat_mem_name_guest(g_jit.mem, g_jit.code_size);
    else LOG("[RED] jit: the code memory %p was not given back to the game (errno %d)", g_jit.mem, errno);
    if (g_jit.fd >= 0) close(g_jit.fd);
    g_jit.fd = -1;
#endif
}

// What the host cannot run as made: svc, reads or writes of thread or counter registers, and x18 (the platform's) as the first register of an instruction. Each word is
// decoded only for those encodings; the first 8 found are logged
static void jit_scan(uint64_t off, uint64_t size) {
    static int reported;
    if (reported >= 8) return;
    const uint32_t *w = (const uint32_t *)(g_jit.rw + off);
    for (uint64_t i = 0; i < size / 4 && reported < 8; i++) {
        uint32_t x = w[i]; const char *why = NULL;
        if ((x & 0xffe0001f) == 0xd4000001) why = "svc";
        else if ((x & 0xffd00000) == 0xd5100000) {   // mrs / msr (register): bits 19-5 the system register
            uint32_t sr = (x >> 5) & 0x7fff;
            if (sr == 0x5e82 || sr == 0x5e83 || sr == 0x5f01 || sr == 0x5f02) why = "thread or counter register";   // tpidr_el0, tpidrro_el0, cntpct_el0, cntvct_el0
        }
        else if ((x & 0x1f) == 18 && (x & 0x7c000000) != 0x14000000) why = "x18";   // Rd / Rt 18 (b and bl have no register there)
        if (why) { reported++; LOG("[RED] jit: generated code at +%#llx: %08x (%s): the host does not rewrite generated code", (unsigned long long)(off + 4 * i), x, why); }
    }
}

static int jit_load_plugin(void) {
    if (!g_jit.nro || g_jit.nro_size < 0x40 || memcmp((const uint8_t *)g_jit.nro + 0x10, "NRO0", 4)) { LOG("[RED] jit: the plugin image is not an NRO"); return 0; }
    uint32_t n = *(const uint32_t *)((const uint8_t *)g_jit.nro + 0x18);
    uint8_t sha[32]; plat_sha256(g_jit.nro, n, sha);
    char hx[17]; for (int k = 0; k < 8; k++) snprintf(hx + 2 * k, 3, "%02x", sha[k]);
    module_t *m = nro_find(sha);
    if (!m) { LOG("[RED] jit: no rewritten NRO with SHA-256 %s… (%u bytes): the plugin is not in the pack's nro.tsv", hx, n); return 0; }
    if (!m->loaded) {
        nro_load(m);
        if (m->init) ((void (*)(void))(m->base + m->init))();   // its _init, as RoModule::CallInit
    }
    fn_resolve resolve = (fn_resolve)module_sym(m, "nnjitpluginResolveBasicSymbols");
    fn_cfg configure = (fn_cfg)module_sym(m, "nnjitpluginConfigure"), prepared = (fn_cfg)module_sym(m, "nnjitpluginOnPrepared");
    g_jit.control = (fn_control)module_sym(m, "nnjitpluginControl");
    g_jit.gen = (fn_gen)module_sym(m, "nnjitpluginGenerateCode");
    if (!resolve || !g_jit.gen) { LOG("[RED] jit: %s has no nnjitpluginResolveBasicSymbols or nnjitpluginGenerateCode", m->name); return 0; }
    g_jit.plugin = m;
    g_jit.rw = jit_views(g_jit.mem, g_jit.code_size);
    if (!g_jit.rw) return 0;
    g_jit.cfg = (jit_cfg){ (uint64_t)(uintptr_t)g_jit.mem, g_jit.code_size, 0, 0, (uint64_t)(uintptr_t)g_jit.mem + g_jit.code_size, g_jit.data_size,
                           (uint64_t)(uintptr_t)g_jit.rw, g_jit.code_size };
    resolve(jit_resolve);
    if (configure) configure(&g_jit.cfg);
    if (prepared) prepared(&g_jit.cfg);
    LOG("jit: plugin %s (SHA-256 %s…) loaded at %p; code runs at %p, the plugin writes it through %p, its state at %p", m->name, hx, (void *)m->base, g_jit.mem, (void *)g_jit.rw,
        (void *)(uintptr_t)g_jit.cfg.state);
    return 1;
}

HLE_FORCE("_ZN2nn3jit10InitializeEv", "the JIT service (jitsrv): the host is the service; nothing to connect", void, h_jit_Init, void) { LOG("jit::Initialize (the host is the JIT service)"); }
HLE_FORCE("_ZN2nn3jit8FinalizeEv", "the JIT service (jitsrv)", void, h_jit_Fini, void) { LOG("jit::Finalize"); }

HLE_FORCE("_ZN2nn3jit20CreateJitEnvironmentEPNS0_9JitHandleERKNS0_27JitEnvironmentConfigurationERKNS0_13JitPluginInfoEPvm",
          "a JIT environment: the plugin NRO from the pack loaded here, the code memory given an executable and a writable view",
          Result, h_jit_Create, uint64_t *handle, const uint64_t *cfg, const uint64_t *plugin, void *mem, uint64_t size) {
    pthread_mutex_lock(&g_jit_mu);
    if (g_jit.made) { pthread_mutex_unlock(&g_jit_mu); LOG("[RED] jit::CreateJitEnvironment: a second environment (the host keeps one)"); return RES_FAIL; }
    g_jit.mem = mem; g_jit.size = size;
    g_jit.code_size = cfg ? cfg[0] : 0; g_jit.data_size = cfg ? cfg[1] : 0;
    if (plugin) { g_jit.nrr = (const void *)plugin[0]; g_jit.nrr_size = (uint32_t)plugin[1]; g_jit.nro = (const void *)plugin[2]; g_jit.nro_size = (uint32_t)plugin[3]; }
    LOG("jit::CreateJitEnvironment: memory %p +%#llx (code %#llx, data %#llx), plugin NRO %p +%#llx, NRR %p +%#llx, plugin info word 4 %#llx",
        mem, (unsigned long long)size, (unsigned long long)g_jit.code_size, (unsigned long long)g_jit.data_size, g_jit.nro, (unsigned long long)g_jit.nro_size,
        g_jit.nrr, (unsigned long long)g_jit.nrr_size, (unsigned long long)(plugin ? plugin[4] : 0));
    if (!mem || !g_jit.code_size || g_jit.data_size < 0x170000 || g_jit.code_size + g_jit.data_size > size) {
        LOG("[RED] jit::CreateJitEnvironment: memory sizes the host does not take (the plugin's state needs 0x170000 bytes of data memory)");
        pthread_mutex_unlock(&g_jit_mu); return RES_FAIL;
    }
    g_jit.ready = jit_load_plugin();
    g_jit.made = 1;
    if (handle) *handle = 1;
    pthread_mutex_unlock(&g_jit_mu);
    return g_jit.ready ? RES_OK : RES_FAIL;
}

HLE_FORCE("_ZN2nn3jit21GetJitEnvironmentInfoENS0_9JitHandleE", "the environment's memory: code at the game's own address", jit_info, h_jit_Info, uint64_t handle) {
    (void)handle;
    jit_info i = { (uint64_t)(uintptr_t)g_jit.mem, (uint64_t)(uintptr_t)g_jit.mem + g_jit.code_size, g_jit.code_size, g_jit.data_size };
    return i;
}

HLE_FORCE("_ZN2nn3jit21DestroyJitEnvironmentENS0_9JitHandleE", "a JIT environment: the code memory back to the game", void, h_jit_Destroy, uint64_t handle) {
    (void)handle;
    pthread_mutex_lock(&g_jit_mu);
    LOG("jit::DestroyJitEnvironment (%llu bytes of code made)", (unsigned long long)g_jit_bytes);
    jit_views_drop();
    module_t *m = g_jit.plugin;   // the plugin stays loaded: a next environment finds it so
    memset(&g_jit, 0, sizeof g_jit); g_jit.fd = -1; g_jit.plugin = m;
    pthread_mutex_unlock(&g_jit_mu);
}

// GenerateCode(CodeRange *code, CodeRange *data, JitHandle, u64 command, const void *in, size_t in_size, const CodeRange &code_free, const CodeRange &data_free,
//              const void *user, size_t user_size, void *out, size_t out_size): the last four on the stack. The game's buffers go to the plugin as they are, except user,
// which the console copies to the service: the plugin writes into it (command 4 stores the input's address and the free offset there), so it gets a copy
HLE_FORCE("_ZN2nn3jit12GenerateCodeEPNS0_9CodeRangeES2_NS0_9JitHandleEmPKvmRKS1_S7_S5_mPvm", "JIT code generation: the plugin's, its code made executable",
          Result, h_jit_Gen, jit_range *code, jit_range *data, uint64_t handle, uint64_t cmd, const void *in, uint64_t in_size, const jit_range *code_free,
          const jit_range *data_free, const void *user, uint64_t user_size, void *out, uint64_t out_size) {
    (void)handle;
    jit_range c = { 0, 0 }, d = { 0, 0 }, cf = code_free ? *code_free : c, df = data_free ? *data_free : d;
    uint32_t ret = (uint32_t)-1;
    uint64_t ucopy[32];
    int ok = 0;
    pthread_mutex_lock(&g_jit_mu);
    if (g_jit.ready && user_size <= sizeof ucopy && cf.offset <= g_jit.code_size && cf.size <= g_jit.code_size - cf.offset) {
        if (user && user_size) memcpy(ucopy, user, user_size);
        g_jit.gen(&ret, &c, &d, &g_jit.cfg, cmd, in, in_size, &cf, &df, user && user_size ? ucopy : NULL, user_size, out, out_size);
        ok = ret == 0 && c.offset <= g_jit.code_size && c.size <= g_jit.code_size - c.offset;
        if (ok && c.size) {
            jit_scan(c.offset, c.size);
            plat_icache_invalidate(g_jit.rw + c.offset, c.size);
            plat_icache_invalidate((uint8_t *)g_jit.mem + c.offset, c.size);
            g_jit_bytes += c.size;
        }
    } else if (g_jit.ready) LOG("[RED] jit::GenerateCode: command %llu with a free range %#llx +%#llx or user data of %#llx bytes the host does not take", (unsigned long long)cmd,
                                (unsigned long long)cf.offset, (unsigned long long)cf.size, (unsigned long long)user_size);
    pthread_mutex_unlock(&g_jit_mu);
    if (code) *code = ok ? c : (jit_range){ 0, 0 };
    if (data) *data = ok ? d : (jit_range){ 0, 0 };
    unsigned k = cmd < 8 ? (unsigned)cmd : 7;
    if (!ok || g_jit_logged[k] < 4 || (g_jit_logged[k] & (g_jit_logged[k] - 1)) == 0) {
        char hin[2 * 16 + 1]; jit_hex(hin, sizeof hin, in, in_size < 16 ? in_size : 16);
        LOG("%sjit::GenerateCode #%u: command %llu, in %p +%#llx [%s], free code %#llx +%#llx, out %p +%#llx: %s, code %#llx +%#llx (%llu bytes made so far)", ok ? "" : "[RED] ",
            g_jit_logged[k] + 1, (unsigned long long)cmd, in, (unsigned long long)in_size, hin, (unsigned long long)cf.offset, (unsigned long long)cf.size, out,
            (unsigned long long)out_size, ok ? "made" : g_jit.ready ? "the plugin failed" : "no plugin", (unsigned long long)c.offset, (unsigned long long)c.size,
            (unsigned long long)g_jit_bytes);
    }
    g_jit_logged[k]++;
    return ok ? RES_OK : RES_FAIL;
}

HLE_FORCE("_ZN2nn3jit7ControlENS0_9JitHandleEmPKvmPvm", "a JIT plugin control call: the plugin's", Result, h_jit_Control,
          uint64_t handle, uint64_t cmd, const void *in, uint64_t in_size, void *out, uint64_t out_size) {
    (void)handle;
    uint32_t ret = (uint32_t)-1;
    pthread_mutex_lock(&g_jit_mu);
    if (g_jit.ready && g_jit.control) g_jit.control(&ret, &g_jit.cfg, cmd, in, in_size, out, out_size);
    pthread_mutex_unlock(&g_jit_mu);
    char h[2 * 16 + 1]; jit_hex(h, sizeof h, in, in_size < 16 ? in_size : 16);
    LOG("%sjit::Control: command %llu, in %p +%#llx [%s], out %p +%#llx: %s", ret ? "[RED] " : "", (unsigned long long)cmd, in, (unsigned long long)in_size, h, out,
        (unsigned long long)out_size, ret == 0 ? "done" : g_jit.ready ? "the plugin failed" : "no plugin");
    return ret == 0 ? RES_OK : RES_FAIL;
}
