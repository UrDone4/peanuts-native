// Networking and peripheral system services (out of scope: online play, local wireless, friends, telemetry, SSL) as seen through newer SDKs: all made "unavailable", the game takes its offline branch.
// Only entry points that go to a service are hooked; library functions that only read and write the game's own buffers (prepo Add / Array / Struct, err ErrorResultVariant, friends getters, socket byte-order conversion) keep running in the SDK.
// Return convention as in hle_friends.c: Result returns RES_FAIL ("saved / submitted" kinds return RES_OK so the game does not retry); bool returns false; events get a bound SystemEvent that never fires.
#include "hle.h"
#include "hle_coop.h"

static _Alignas(16) uint8_t g_ev_ldn[0x100];

// ---------- prepo: telemetry reports. Saving / submitting all report success; nothing is sent ----------
HLE_FORCE("_ZN2nn5prepo10PlayReport4SaveERKNS_7account3UidE", "telemetry report save (user); nothing is sent, reports success", Result, h_prepo_SaveU, void *self, const void *uid) { (void)self; (void)uid; return RES_OK; }
HLE_FORCE("_ZN2nn5prepo10PlayReport4SaveEv", "telemetry report save; nothing is sent, reports success", Result, h_prepo_Save, void *self) { (void)self; return RES_OK; }
// Send returns a nontrivial AsyncContext in the caller's x8 storage. The SDK's Result constructor creates a completed context with no IPC object.
static void prepo_complete_send(void *out) __attribute__((used));
static void prepo_complete_send(void *out) {
    void (*init)(void *, Result) = guest_sym("_ZN2nn5prepo12AsyncContextC1ENS_6ResultE");
    if (!init) die("prepo: missing AsyncContext(Result) constructor");
    init(out, RES_OK);
}
static void h_prepo_SendU(void) __attribute__((naked));
HLE_FORCE("_ZN2nn5prepo10PlayReport4SendERKNS_7account3UidE", "telemetry send (user); completes offline without a service session", void, h_prepo_SendU, void) {
    __asm__("mov x0, x8\n\tb " PLAT_ASM_SYM(prepo_complete_send));
}
HLE_FORCE("_ZN2nn5prepo10InitializeEv", "telemetry init: the original connects to the prepo service (through sm), the host has no service process; no-op (Engage calls it explicitly)", Result, h_prepo_Init, void) { return RES_OK; }
// Add the session ID / connection status to a report: on hardware these first connect to the prepo service for the session (Super Mario 3D World + Bowser's Fury calls them entering the save select); the host adds nothing and reports success
HLE_FORCE("_ZN2nn5prepo12AddSessionIdEPNS0_10PlayReportEPKc", "telemetry session ID: no service connection, nothing added, reports success", Result, h_prepo_AddSess, void *rep, const char *key) { (void)rep; (void)key; return RES_OK; }
HLE_FORCE("_ZN2nn5prepo27AddInternetConnectionStatusEPNS0_10PlayReportEPKcS4_S4_", "telemetry internet connection status: no service connection, nothing added, reports success", Result, h_prepo_AddNet, void *rep, const char *a, const char *b, const char *c) { (void)rep; (void)a; (void)b; (void)c; return RES_OK; }
HLE_FORCE("_ZN2nn5prepo28RequestImmediateTransmissionEv", "telemetry immediate upload; nothing is sent, reports success", Result, h_prepo_Tx, void) { return RES_OK; }

// ---------- ldn: local wireless. With a co-op node (DM_COOP set, hle_coop.c) the calls are the portable co-op module's; without, as before: initialization fails, state is always "none" ----------
#define LDN_N coop_node *cn = dm_coop_node()
HLE_FORCE("_ZN2nn3ldn10InitializeEv", "local wireless: the co-op module's (DM_COOP), else cut: initialization fails", Result, h_ldn_Init, void) { LDN_N; int64_t r_ = cn ? (int64_t)coop_ldn_initialize(cn) : (int64_t)(RES_FAIL); dm_coop_trace(__func__, r_); return r_; }
HLE_FORCE("_ZN2nn3ldn8FinalizeEv", "local wireless: the co-op module's, else cut", void, h_ldn_Fini, void) { LDN_N; dm_coop_trace(__func__, 0); if (cn) coop_ldn_finalize(cn); dm_coop_set_event(NULL); }
HLE_FORCE("_ZN2nn3ldn8GetStateEv", "local wireless: the co-op module's state, else 0 (none)", int, h_ldn_State, void) { LDN_N; int64_t r_ = cn ? (int64_t)coop_ldn_state(cn) : (int64_t)(0); dm_coop_trace(__func__, r_); return r_; }
HLE_FORCE("_ZN2nn3ldn22AttachStateChangeEventEPNS_2os15SystemEventTypeE", "local wireless state event: bound; signalled by the co-op module's state changes, never otherwise", void, h_ldn_Attach, void *ev) { hle_bind_system_event(ev, 0); dm_coop_set_event(ev); (void)g_ev_ldn; dm_coop_trace(__func__, 0); }
HLE_FORCE("_ZN2nn3ldn11OpenStationEv", "local wireless: the co-op module's, else cut", Result, h_ldn_OpenSta, void) { LDN_N; int64_t r_ = cn ? (int64_t)coop_ldn_open_station(cn) : (int64_t)(RES_FAIL); dm_coop_trace(__func__, r_); return r_; }
HLE_FORCE("_ZN2nn3ldn12CloseStationEv", "local wireless: the co-op module's, else cut", Result, h_ldn_CloseSta, void) { LDN_N; int64_t r_ = cn ? (int64_t)coop_ldn_close_station(cn) : (int64_t)(RES_FAIL); dm_coop_trace(__func__, r_); return r_; }
HLE_FORCE("_ZN2nn3ldn15OpenAccessPointEv", "local wireless: the co-op module's, else cut", Result, h_ldn_OpenAp, void) { LDN_N; int64_t r_ = cn ? (int64_t)coop_ldn_open_ap(cn) : (int64_t)(RES_FAIL); dm_coop_trace(__func__, r_); return r_; }
HLE_FORCE("_ZN2nn3ldn16CloseAccessPointEv", "local wireless: the co-op module's, else cut", Result, h_ldn_CloseAp, void) { LDN_N; int64_t r_ = cn ? (int64_t)coop_ldn_close_ap(cn) : (int64_t)(RES_FAIL); dm_coop_trace(__func__, r_); return r_; }
HLE_FORCE("_ZN2nn3ldn10DisconnectEv", "local wireless: the co-op module's, else cut", Result, h_ldn_Disc, void) { LDN_N; int64_t r_ = cn ? (int64_t)coop_ldn_disconnect(cn) : (int64_t)(RES_FAIL); dm_coop_trace(__func__, r_); return r_; }
HLE_FORCE("_ZN2nn3ldn14DestroyNetworkEv", "local wireless: the co-op module's, else cut", Result, h_ldn_Destroy, void) { LDN_N; int64_t r_ = cn ? (int64_t)coop_ldn_destroy_network(cn) : (int64_t)(RES_FAIL); dm_coop_trace(__func__, r_); return r_; }
HLE_FORCE("_ZN2nn3ldn4ScanEPNS0_11NetworkInfoEPiiRKNS0_10ScanFilterEi", "local wireless scan: the co-op module's, else cut: 0 found", Result, h_ldn_Scan, void *out, int *n, int max, const void *f, int ch) {
    LDN_N; dm_coop_trace(__func__, cn ? 1 : 0); if (cn) return coop_ldn_scan(cn, out, n, max, f, ch); if (n) *n = 0; return RES_FAIL; }
// the private calls (a session the stations know in advance) and the accept filter are Peanuts Co-op's too
HLE_FORCE("_ZN2nn3ldn11ScanPrivateEPNS0_11NetworkInfoEPiiRKNS0_10ScanFilterEi", "local wireless scan: the co-op module's, else cut: 0 found", Result, h_ldn_ScanP, void *out, int *n, int max, const void *f, int ch) {
    LDN_N; dm_coop_trace(__func__, cn ? 1 : 0); if (cn) return coop_ldn_scan(cn, out, n, max, f, ch); if (n) *n = 0; return RES_FAIL; }

HLE_FORCE("_ZN2nn3ldn13CreateNetworkERKNS0_13NetworkConfigERKNS0_14SecurityConfigERKNS0_10UserConfigE", "local wireless: the co-op module's, else cut", Result, h_ldn_Create,
          const void *a, const void *b, const void *c) { LDN_N; int64_t r_ = cn ? (int64_t)coop_ldn_create_network(cn, a, b, c) : (int64_t)(RES_FAIL); dm_coop_trace(__func__, r_); return r_; }
// CreateNetworkPrivate
HLE_FORCE("_ZN2nn3ldn20CreateNetworkPrivateERKNS0_13NetworkConfigERKNS0_14SecurityConfigERKNS0_17SecurityParameterERKNS0_10UserConfigEiPKNS0_12AddressEntryE", "local wireless: the co-op module's, else cut",
          Result, h_ldn_CreateP, const void *a, const void *b, const void *c, const void *d, int n, const void *e) { LDN_N; int64_t r_ = cn ? (int64_t)coop_ldn_create_network_private(cn, a, b, c, d, n, e) : (int64_t)(RES_FAIL); dm_coop_trace(__func__, r_); return r_; }

HLE_FORCE("_ZN2nn3ldn7ConnectERKNS0_11NetworkInfoERKNS0_14SecurityConfigERKNS0_10UserConfigEiNS0_13ConnectOptionE", "local wireless: the co-op module's, else cut", Result, h_ldn_Connect,
          const void *a, const void *b, const void *c, int v, int o) { LDN_N; int64_t r_ = cn ? (int64_t)coop_ldn_connect(cn, a, b, c, v, o) : (int64_t)(RES_FAIL); dm_coop_trace(__func__, r_); return r_; }
// ConnectPrivate
HLE_FORCE("_ZN2nn3ldn14ConnectPrivateERKNS0_13NetworkConfigERKNS0_14SecurityConfigERKNS0_17SecurityParameterERKNS0_10UserConfigEiNS0_13ConnectOptionE", "local wireless: the co-op module's, else cut",
          Result, h_ldn_ConnectP, const void *a, const void *b, const void *c, const void *d, int v, int o) { LDN_N; int64_t r_ = cn ? (int64_t)coop_ldn_connect_private(cn, a, b, c, d, v, o) : (int64_t)(RES_FAIL); dm_coop_trace(__func__, r_); return r_; }

HLE_FORCE("_ZN2nn3ldn14GetNetworkInfoEPNS0_11NetworkInfoE", "local wireless: the co-op module's, else cut", Result, h_ldn_NetInfo, void *o) { LDN_N; int64_t r_ = cn ? (int64_t)coop_ldn_network_info(cn, o) : (int64_t)(RES_FAIL); dm_coop_trace(__func__, r_); return r_; }
HLE_FORCE("_ZN2nn3ldn14GetIpv4AddressEPNS0_11Ipv4AddressEPNS0_10SubnetMaskE", "local wireless: the co-op module's, else cut", Result, h_ldn_Ip, uint32_t *a, uint32_t *m) {
    LDN_N; if (cn) return coop_ldn_ipv4(cn, a, m); if (a) *a = 0; if (m) *m = 0; return RES_FAIL; }
HLE_FORCE("_ZN2nn3ldn20GetSecurityParameterEPNS0_17SecurityParameterE", "local wireless: the co-op module's, else cut", Result, h_ldn_SecPrm, void *o) { LDN_N; int64_t r_ = cn ? (int64_t)coop_ldn_security_parameter(cn, o) : (int64_t)(RES_FAIL); dm_coop_trace(__func__, r_); return r_; }
HLE_FORCE("_ZN2nn3ldn16SetAdvertiseDataEPKvm", "local wireless: the co-op module's, else cut", Result, h_ldn_Adv, const void *d, uint64_t n) { LDN_N; int64_t r_ = cn ? (int64_t)coop_ldn_set_advertise(cn, d, n) : (int64_t)(RES_FAIL); dm_coop_trace(__func__, r_); return r_; }
HLE_FORCE("_ZN2nn3ldn19GetDisconnectReasonEv", "local wireless: the co-op module's, else 0", int, h_ldn_DiscReason, void) { LDN_N; int64_t r_ = cn ? (int64_t)coop_ldn_disconnect_reason(cn) : (int64_t)(0); dm_coop_trace(__func__, r_); return r_; }
// the accept filter (MacAddress, 6 bytes, comes in one register: its first byte lowest)
HLE_FORCE("_ZN2nn3ldn20AddAcceptFilterEntryENS0_10MacAddressE", "local wireless: the co-op module's accept filter, else cut", Result, h_ldn_Filter, uint64_t mac) {
    LDN_N; uint8_t m[6]; for (int i = 0; i < 6; i++) m[i] = (uint8_t)(mac >> (8 * i));
    int64_t r_ = cn ? (int64_t)coop_ldn_add_accept_filter(cn, m) : (int64_t)(RES_FAIL); dm_coop_trace(__func__, r_); return r_; }

HLE_FORCE("_ZN2nn3ldn22SetStationAcceptPolicyENS0_12AcceptPolicyE", "local wireless: the co-op module's, else cut", Result, h_ldn_Policy, int p) { LDN_N; int64_t r_ = cn ? (int64_t)coop_ldn_set_accept_policy(cn, p) : (int64_t)(RES_FAIL); dm_coop_trace(__func__, r_); return r_; }
HLE_FORCE("_ZN2nn3ldn6RejectENS0_11Ipv4AddressE", "local wireless: the co-op module's, else cut", Result, h_ldn_Reject, uint32_t a) { LDN_N; int64_t r_ = cn ? (int64_t)coop_ldn_reject(cn, a) : (int64_t)(RES_FAIL); dm_coop_trace(__func__, r_); return r_; }
HLE_FORCE("_ZN2nn3ldn16GetNetworkConfigEPNS0_13NetworkConfigE", "local wireless: the co-op module's, else cut", Result, h_ldn_NetCfg, void *o) { LDN_N; int64_t r_ = cn ? (int64_t)coop_ldn_network_config(cn, o) : (int64_t)(RES_FAIL); dm_coop_trace(__func__, r_); return r_; }
// How the console's radio is shared with its wireless controllers while the LDN runs: nothing to set here. Unhooked it reaches the SDK's own call, whose service object only the SDK's
// Initialize makes (hooked above): a null read (Super Smash Bros. Ultimate calls it right after Initialize)
HLE_FORCE("_ZN2nn3ldn32SetWirelessControllerRestrictionENS0_29WirelessControllerRestrictionE", "local wireless: wireless controllers alongside it; nothing to set, reports success with the co-op module, else cut", Result, h_ldn_WlCtl, int r) {
    LDN_N; (void)r; int64_t r_ = cn ? (int64_t)RES_OK : (int64_t)(RES_FAIL); dm_coop_trace(__func__, r_); return r_; }

// ---------- socket: offline. Initialization succeeds (the network library's global init depends on it), every later operation fails with errno = ENETDOWN ----------
enum { SK_ENETDOWN = 100, SK_ENETDOWN_OFF = 50, SK_EAI_FAIL = 4 };   // Linux's ENETDOWN, as Horizon numbers socket errors (hle_net.c SK_ENETDOWN), only with a co-op node; SK_ENETDOWN_OFF without one   //
// With a co-op node GetLastErrno reads the shared socket error code. Offline keeps the
// legacy thread-error behavior (including eventfds) exactly as before.
static int sk_plain_fail(void) { if (dm_coop_node()) dm_sk_seterr(SK_ENETDOWN); return -1; }
HLE_FORCE("_ZN2nn6socket10InitializeEPvmmi", "connects to the bsd socket service; offline, creates no session (cut)", Result, h_sk_Init4, void *mem, uint64_t sz, uint64_t alloc, int conc) { (void)mem; (void)sz; (void)alloc; (void)conc; return RES_OK; }
HLE_FORCE("_ZN2nn6socket8FinalizeEv", "pairs with Initialize (cut)", Result, h_sk_Fini, void) { return RES_OK; }
HLE_FORCE("_ZN2nn6socket12GetLastErrnoEv", "offline: ENETDOWN", int, h_sk_Errno, void) { return dm_coop_node() ? dm_sk_geterr() : SK_ENETDOWN_OFF; }   // FreeBSD's 50 without a co-op node, as before (hle_net.c SK_ENETDOWN_OFF)
HLE_FORCE("_ZN2nn6socket6SocketEiii", "offline (cut): -1", int, h_sk_Socket3i, int a, int b, int c) { coop_node *cn = dm_coop_node(); if (cn) return dm_coop_ret(coop_vnet_socket(cn, a, b, c)); return sk_plain_fail(); }
HLE_FORCE("_ZN2nn6socket8ShutdownEii", "offline (cut)", int, h_sk_Shutdown, int s, int h) { (void)h; if (dm_coop_vfd(s)) return 0; return sk_plain_fail(); }
HLE_FORCE("_ZN2nn6socket4BindEiPK8sockaddrj", "offline (cut)", int, h_sk_Bind, int s, const void *a, unsigned n) { if (dm_coop_vfd(s)) return dm_coop_ret(coop_vnet_bind(dm_coop_node(), s, a, n)); return sk_plain_fail(); }
int dm_sk_poll(void *fds, uint64_t n, int ms);   // hle_net.c: nothing to wait on → the timeout passes, 0; else -1
int dm_sk_select(int nfds, const uint64_t *r, const uint64_t *w, const uint64_t *e, const int64_t *tv);
HLE_FORCE("_ZN2nn6socket4PollEP6pollfdmi", "offline: waits out the timeout when there is nothing to wait on, else fails", int, h_sk_Poll, void *p, uint64_t n, int t) { return dm_sk_poll(p, n, t); }
// SDK 4's Select with plain fd_set / timeval (Dark Souls Remastered)
HLE_FORCE("_ZN2nn6socket6SelectEiP6fd_setS2_S2_P7timeval", "offline: waits out the timeout when there is nothing to wait on, else fails", int, h_sk_Select2, int n, void *r, void *w, void *e, void *t) { return dm_sk_select(n, r, w, e, t); }
HLE_FORCE("_ZN2nn6socket6SendToEiPKvmiPK8sockaddrj", "offline (cut)", long, h_sk_SendTo, int s, const void *b, unsigned long n, int f, const void *a, unsigned al) { if (dm_coop_vfd(s)) return dm_coop_ret(coop_vnet_sendto(dm_coop_node(), s, b, n, f, a, al)); return sk_plain_fail(); }
HLE_FORCE("_ZN2nn6socket6SendToEiPKvmNS0_7MsgFlagEPKNS0_8SockAddrEj", "offline (cut)", long, h_sk_SendTo2, int s, const void *b, unsigned long n, int f, const void *a, unsigned al) { if (dm_coop_vfd(s)) return dm_coop_ret(coop_vnet_sendto(dm_coop_node(), s, b, n, f, a, al)); return sk_plain_fail(); }
HLE_FORCE("_ZN2nn6socket8RecvFromEiPvmiP8sockaddrPj", "offline (cut)", long, h_sk_RecvFrom2, int s, void *b, unsigned long n, int f, void *a, unsigned *al) { if (dm_coop_vfd(s)) return dm_coop_ret(coop_vnet_recvfrom(dm_coop_node(), s, b, n, f, a, al)); return sk_plain_fail(); }
HLE_FORCE("_ZN2nn6socket11GetAddrInfoEPKcS2_PK8addrinfoPPS3_", "name resolution (cut): EAI_FAIL", int, h_sk_Gai2, const char *h, const char *s, const void *hint, void **res) { (void)h; (void)s; (void)hint; if (res) *res = NULL; return SK_EAI_FAIL; }
HLE_FORCE("_ZN2nn6socket12FreeAddrInfoEP8addrinfo", "pairs with GetAddrInfo (cut)", void, h_sk_FreeAi2, void *ai) { (void)ai; }
HLE_FORCE("_ZN2nn6socket11GAIStrErrorENS0_7AiErrnoE", "resolver error text", const char *, h_sk_GaiStr, int e) { (void)e; return "network unavailable"; }
// SDK 11's overloads with plain sockaddr / int arguments (Big Brain Academy: Brain vs. Brain, through Pia)
HLE_FORCE("_ZN2nn6socket7ConnectEiPK8sockaddrj", "offline (cut); a co-op datagram socket's default destination", int, h_sk_Connect2, int s, const void *a, unsigned n) { if (dm_coop_vfd(s)) return dm_coop_ret(coop_vnet_connect(dm_coop_node(), s, a, n)); return sk_plain_fail(); }
HLE_FORCE("_ZN2nn6socket6AcceptEiP8sockaddrPj", "offline (cut)", int, h_sk_Accept2, int s, void *a, unsigned *n) { (void)s; (void)a; (void)n; return sk_plain_fail(); }
HLE_FORCE("_ZN2nn6socket11GetSockNameEiP8sockaddrPj", "offline (cut)", int, h_sk_GetSockName2, int s, void *a, unsigned *n) { if (dm_coop_vfd(s)) return dm_coop_ret(coop_vnet_getsockname(dm_coop_node(), s, a, n)); return sk_plain_fail(); }
HLE_FORCE("_ZN2nn6socket10GetSockOptEiiiPvPj", "offline (cut)", int, h_sk_GetSockOpt2, int s, int l, int o, void *v, unsigned *n) { if (dm_coop_vfd(s)) return dm_coop_ret(coop_vnet_getsockopt(dm_coop_node(), s, l, o, v, n)); return sk_plain_fail(); }
HLE_FORCE("_ZN2nn6socket10SetSockOptEiiiPKvj", "offline (cut)", int, h_sk_SetSockOpt2, int s, int l, int o, const void *v, unsigned n) { if (dm_coop_vfd(s)) return dm_coop_ret(coop_vnet_setsockopt(dm_coop_node(), s, l, o, v, n)); return sk_plain_fail(); }
HLE_FORCE("_ZN2nn6socket5FcntlEiiz", "offline (cut)", int, h_sk_Fcntl2, int s, int c, long a) { if (dm_coop_vfd(s)) return dm_coop_ret(coop_vnet_fcntl(dm_coop_node(), s, c, (int)a)); return sk_plain_fail(); }
HLE_FORCE("_ZN2nn6socket4RecvEiPvmi", "offline (cut)", long, h_sk_Recv2, int s, void *b, unsigned long n, int f) { if (dm_coop_vfd(s)) return dm_coop_ret(coop_vnet_recvfrom(dm_coop_node(), s, b, n, f, NULL, NULL)); return sk_plain_fail(); }
// Ioctl: FIONREAD (the next datagram's size; Unreal Engine's socket layer asks it before it reads) and FIONBIO on a co-op datagram socket
HLE_FORCE("_ZN2nn6socket5IoctlEijPvm", "offline (cut); FIONREAD / FIONBIO on a co-op datagram socket", int, h_sk_Ioctl, int s, uint32_t req, void *d, uint64_t n) {
    (void)n; if (dm_coop_vfd(s)) return dm_coop_ret(coop_vnet_ioctl(dm_coop_node(), s, req, d)); return sk_plain_fail(); }
HLE_FORCE("_ZN2nn6socket5IoctlEiNS0_12IoctlCommandEPvm", "offline (cut); FIONREAD / FIONBIO on a co-op datagram socket", int, h_sk_IoctlE, int s, uint32_t req, void *d, uint64_t n) {
    (void)n; if (dm_coop_vfd(s)) return dm_coop_ret(coop_vnet_ioctl(dm_coop_node(), s, req, d)); return sk_plain_fail(); }

HLE_FORCE("_ZN2nn6socket4SendEiPKvmi", "offline (cut)", long, h_sk_Send2, int s, const void *b, unsigned long n, int f) { if (dm_coop_vfd(s)) return dm_coop_ret(coop_vnet_sendto(dm_coop_node(), s, b, n, f, NULL, 0)); return sk_plain_fail(); }

// ---------- irsensor: the Joy-Con IR camera (Big Brain Academy: Brain vs. Brain's input layer makes one per controller). The host has none: every camera is unconnected,
// processors cannot run and report no states. The default-config getters and MakeRect only fill the game's structs and keep running in the SDK ----------
enum { IRS_UNCONNECTED = 2 };   // IrCameraStatus: 0 available, 1 unsupported, 2 unconnected (the game takes 0 as "available", main+0x497fd4)
HLE_FORCE("_ZN2nn8irsensor17GetIrCameraHandleERKj", "IR camera handle of a controller (player number in the low byte)", uint32_t, h_irs_Handle, const uint32_t *npad) { return *npad & 0xff; }
HLE_FORCE("_ZN2nn8irsensor10InitializeERKNS0_14IrCameraHandleE", "IR camera (cut): nothing to initialize", void, h_irs_Init, const void *h) { (void)h; }
HLE_FORCE("_ZN2nn8irsensor8FinalizeERKNS0_14IrCameraHandleE", "IR camera (cut)", void, h_irs_Fini, const void *h) { (void)h; }
HLE_FORCE("_ZN2nn8irsensor17GetIrCameraStatusERKNS0_14IrCameraHandleE", "IR camera (cut): unconnected", int, h_irs_Status, const void *h) { (void)h; return IRS_UNCONNECTED; }
HLE_FORCE("_ZN2nn8irsensor18StopImageProcessorERKNS0_14IrCameraHandleE", "IR camera (cut)", void, h_irs_Stop, const void *h) { (void)h; }
HLE_FORCE("_ZN2nn8irsensor18RunMomentProcessorERKNS0_14IrCameraHandleERKNS0_21MomentProcessorConfigE", "IR camera (cut)", Result, h_irs_RunMoment, const void *h, const void *c) { (void)h; (void)c; return RES_FAIL; }
HLE_FORCE("_ZN2nn8irsensor22RunClusteringProcessorERKNS0_14IrCameraHandleERKNS0_25ClusteringProcessorConfigE", "IR camera (cut)", Result, h_irs_RunCluster, const void *h, const void *c) { (void)h; (void)c; return RES_FAIL; }
HLE_FORCE("_ZN2nn8irsensor15RunHandAnalysisERKNS0_14IrCameraHandleERKNS0_18HandAnalysisConfigE", "IR camera (cut)", Result, h_irs_RunHand, const void *h, const void *c) { (void)h; (void)c; return RES_FAIL; }
HLE_FORCE("_ZN2nn8irsensor25RunImageTransferProcessorERKNS0_14IrCameraHandleERKNS0_28ImageTransferProcessorConfigEPvm", "IR camera (cut)", Result, h_irs_RunImage,
          const void *h, const void *c, void *b, size_t n) { (void)h; (void)c; (void)b; (void)n; return RES_FAIL; }
HLE_FORCE("_ZN2nn8irsensor25RunImageTransferProcessorERKNS0_14IrCameraHandleERKNS0_30ImageTransferProcessorExConfigEPvm", "IR camera (cut)", Result, h_irs_RunImageEx,
          const void *h, const void *c, void *b, size_t n) { (void)h; (void)c; (void)b; (void)n; return RES_FAIL; }
HLE_FORCE("_ZN2nn8irsensor24GetMomentProcessorStatesEPNS0_20MomentProcessorStateEPiiRKNS0_14IrCameraHandleE", "IR camera (cut): 0 states", Result, h_irs_Moment,
          void *s, int *n, int max, const void *h) { (void)s; (void)max; (void)h; if (n) *n = 0; return RES_FAIL; }
HLE_FORCE("_ZN2nn8irsensor28GetClusteringProcessorStatesEPNS0_24ClusteringProcessorStateEPiiRKNS0_14IrCameraHandleE", "IR camera (cut): 0 states", Result, h_irs_Cluster,
          void *s, int *n, int max, const void *h) { (void)s; (void)max; (void)h; if (n) *n = 0; return RES_FAIL; }
HLE_FORCE("_ZN2nn8irsensor25GetHandAnalysisImageStateEPNS0_22HandAnalysisImageStateEPiilRKNS0_14IrCameraHandleE", "IR camera (cut): 0 states", Result, h_irs_HandImage,
          void *s, int *n, int max, int64_t since, const void *h) { (void)s; (void)max; (void)since; (void)h; if (n) *n = 0; return RES_FAIL; }
HLE_FORCE("_ZN2nn8irsensor30GetHandAnalysisSilhouetteStateEPNS0_27HandAnalysisSilhouetteStateEPiilRKNS0_14IrCameraHandleE", "IR camera (cut): 0 states", Result, h_irs_HandSil,
          void *s, int *n, int max, int64_t since, const void *h) { (void)s; (void)max; (void)since; (void)h; if (n) *n = 0; return RES_FAIL; }
HLE_FORCE("_ZN2nn8irsensor30GetImageTransferProcessorStateEPNS0_27ImageTransferProcessorStateEPvmRKNS0_14IrCameraHandleE", "IR camera (cut)", Result, h_irs_ImageState,
          void *s, void *b, size_t n, const void *h) { (void)s; (void)b; (void)n; (void)h; return RES_FAIL; }

// ---------- ssl: offline, creating a context fails ----------
HLE_FORCE("_ZN2nn3ssl7Context15ImportClientPkiEPmPKcS4_jj", "SSL (cut)", Result, h_ssl_ImpCli, void *self, uint64_t *id, const char *a, const char *b, unsigned x, unsigned y) { (void)self; (void)a; (void)b; (void)x; (void)y; if (id) *id = 0; return RES_FAIL; }
HLE_FORCE("_ZN2nn3ssl7Context15ImportServerPkiEPmPKcjNS0_17CertificateFormatE", "SSL (cut)", Result, h_ssl_ImpSrv, void *self, uint64_t *id, const char *a, unsigned n, int f) { (void)self; (void)a; (void)n; (void)f; if (id) *id = 0; return RES_FAIL; }
HLE_FORCE("_ZN2nn3ssl7Context9ImportCrlEPmPKcj", "SSL (cut)", Result, h_ssl_ImpCrl, void *self, uint64_t *id, const char *a, unsigned n) { (void)self; (void)a; (void)n; if (id) *id = 0; return RES_FAIL; }
HLE_FORCE("_ZN2nn3ssl14BuiltInManager22GetBuiltInCertificatesEPPNS0_26BuiltInCertificateInfoBaseEPhjPNS0_15CaCertificateIdEj", "SSL (cut)", Result, h_ssl_Certs,
          void **out, uint8_t *buf, unsigned bn, void *ids, unsigned n) { (void)buf; (void)bn; (void)ids; (void)n; if (out) *out = NULL; return RES_FAIL; }

// ---------- nifm / nsd: offline ----------
HLE_FORCE("_ZN2nn4nifm19SetLocalNetworkModeEb", "the local network mode switch: kept for IsNetworkAvailable with a co-op node (hle_net.c)", void, h_nifm_LocalMode, unsigned on) { dm_nifm_local_mode(on & 1); }
HLE_FORCE("_ZN2nn4nifm27SubmitNetworkRequestAndWaitEv", "offline: the network request is not submitted (returns at once, IsNetworkAvailable is always false)", void, h_nifm_SubmitWait, void) {}
HLE_FORCE("_ZN2nn4nifm22GetCurrentIpConfigInfoEP7in_addrS2_S2_S2_S2_", "offline: no IP configuration", Result, h_nifm_IpCfg, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d, uint32_t *e) {
    uint32_t *p[5] = {a, b, c, d, e}; for (int i = 0; i < 5; i++) if (p[i]) *p[i] = 0; return RES_FAIL;
}
// SDK 10's functions of the same name take socket::InAddr / in_addr, exactly the other way round from the generation above and in hle_net.c (Super Mario 3D World + Bowser's Fury)
HLE_FORCE("_ZN2nn4nifm22GetCurrentIpConfigInfoEPNS_6socket6InAddrES3_S3_S3_S3_", "offline: no IP configuration (SDK 10 overload)", Result, h_nifm_IpCfg10, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d, uint32_t *e) {
    uint32_t *p[5] = {a, b, c, d, e}; for (int i = 0; i < 5; i++) if (p[i]) *p[i] = 0; return RES_FAIL;
}
HLE_FORCE("_ZN2nn4nifm26GetCurrentPrimaryIpAddressEP7in_addr", "offline: no IP (SDK 10 overload)", Result, h_nifm_GetIp10, uint32_t *a) { if (a) *a = 0; return RES_FAIL; }
// SDK 21 (Star Fox): the IPv4 and IPv6 configurations at once, with their counts
HLE_FORCE("_ZN2nn4nifm18GetCurrentIpConfigEPNS0_10Ipv4ConfigEPiPNS0_10Ipv6ConfigES3_ii", "offline: no IP configuration (SDK 21 overload)", Result, h_nifm_IpCfg21,
          void *v4, int *n4, void *v6, int *n6, int c4, int c6) { (void)v4; (void)v6; (void)c4; (void)c6; if (n4) *n4 = 0; if (n6) *n6 = 0; return RES_FAIL; }
// EnvironmentIdentifier = char[8]: retail environment "lp1"
HLE_FORCE("_ZN2nn3nsd24GetEnvironmentIdentifierEPNS0_21EnvironmentIdentifierE", "server environment name: retail lp1", void, h_nsd_EnvId, char *out) { memset(out, 0, 8); memcpy(out, "lp1", 3); }
// the SDK's application environment query returns the retail enum (Lp = 1) for the same environment.
HLE_FORCE("_ZN2nn3nsd35GetApplicationServerEnvironmentTypeEv", "server environment type: retail lp", uint32_t, h_nsd_EnvType, void) { return 1; }

// ---------- friends: newer SDK overloads ----------
HLE_FORCE("_ZN2nn7friends12SetAllocatorEPFPvmEPFvS1_mE", "friends library allocator; no session is created, ignored", void, h_fr_SetAlloc, void *a, void *f) { (void)a; (void)f; }
HLE_FORCE("_ZN2nn7friends13GetFriendListEPiPNS0_6FriendERKNS_7account3UidEiiRKNS0_12FriendFilterE", "friend list is empty (cut)", Result, h_fr_List2,
          int *count, void *out, const void *uid, int off, int n, const void *filt) { (void)out; (void)uid; (void)off; (void)n; (void)filt; if (count) *count = 0; return RES_FAIL; }
HLE_FORCE("_ZN2nn7friends27CheckFriendListAvailabilityEPbRKNS_7account3UidE", "friend list unavailable (cut)", Result, h_fr_ListAvail, uint8_t *out, const void *uid) { (void)uid; *out = 0; return RES_OK; }
HLE_FORCE("_ZN2nn7friends32CheckBlockedUserListAvailabilityEPbRKNS_7account3UidE", "blocked user list unavailable (cut)", Result, h_fr_BlockedAvail, uint8_t *out, const void *uid) { (void)uid; if (out) *out = 0; return RES_OK; }
HLE_FORCE("_ZN2nn7friends25EnsureFriendListAvailableEPNS0_12AsyncContextERKNS_7account3UidE", "friend list (cut): the request fails at once", Result, h_fr_ListEnsure, void *ctx, const void *uid) { (void)ctx; (void)uid; return RES_FAIL; }
HLE_FORCE("_ZN2nn7friends12AsyncContext7HasDoneEPb", "async context: always done", Result, h_fr_AcHasDone, void *self, uint8_t *done) { (void)self; *done = 1; return RES_OK; }
// succeeds while a co-op node exists, as the older overload (hle_friends.c, local play's play history)
HLE_FORCE("_ZN2nn7friends14AddPlayHistoryERKNS_7account3UidERKNS0_26PlayHistoryRegistrationKeyERKNS0_15InAppScreenNameESA_", "play history: registered nowhere; succeeds while a co-op node exists, else cut",
          Result, h_fr_PlayHist2, const void *uid, const void *key, const void *a, const void *b) { (void)uid; (void)key; (void)a; (void)b; return dm_coop_node() ? RES_OK : RES_FAIL; }

// ---------- ngc: newer SDK overloads (with bool). Always judged as no profanity ----------
HLE_FORCE("_ZN2nn3ngc15ProfanityFilter10InitializeEPvmb", "profanity filter init; the host has no word list", Result, h_ngc_Init3, void *self, void *work, uint64_t sz, unsigned check) { (void)self; (void)work; (void)sz; (void)check; return RES_OK; }
HLE_FORCE("_ZN2nn3ngc15ProfanityFilter19CheckProfanityWordsEPjjPPKDsm", "profanity check: no profanity in anything", Result, h_ngc_Check16, void *self, uint32_t *out, unsigned mask, const void **words, uint64_t n) {
    (void)self; (void)mask; (void)words; for (uint64_t i = 0; out && i < n; i++) out[i] = 0; return RES_OK;
}
// The China-region checks (Cruis'n Blast's name entry after a race) go to the ngct:u service through nn::ngc::t::Match, which the host does not serve
HLE_FORCE("_ZN2nn3ngc47CheckProfanityWordsInTextForPlatformRegionChinaEPbPKc", "China-region profanity check (ngct:u): no profanity", Result, h_ngc_CheckCn, uint8_t *out, const char *text) { (void)text; if (out) *out = 0; return RES_OK; }
HLE_FORCE("_ZN2nn3ngc46MaskProfanityWordsInTextForPlatformRegionChinaEPc", "China-region profanity masking (ngct:u): nothing is masked", Result, h_ngc_MaskCn, char *text) { (void)text; return RES_OK; }

// ---------- err: error display applet. Only logged, no UI is shown ----------
// every nn::err stand-in runs on the host's big stack (HLE_FORCE_BIG, hle_bigstack.c). Games call them from any thread, and Mario Kart 8 Deluxe's local
// play shows its errors from a thread with a 4 KiB stack: the log line's fprintf (and DM_APPLET's own lines) ran past it (SIGSEGV). On hardware the call only starts the applet
HLE_FORCE_BIG("_ZN2nn3err9ShowErrorENS0_9ErrorCodeE", "error display applet; the host only logs it", void, h_err_ShowCode, uint64_t code) { DM_APPLET("error"); LOG("game asks to show an error: %04u-%04u", (unsigned)(code & 0xffffffff), (unsigned)(code >> 32)); }
HLE_FORCE_BIG("_ZN2nn3err9ShowErrorERKNS0_18ErrorResultVariantE", "error display applet; the host only logs it", void, h_err_ShowVar, const void *v) { DM_APPLET("error"); (void)v; LOG("game asks to show an error (ErrorResultVariant)"); }
HLE_FORCE_BIG("_ZN2nn3err40ShowUnacceptableAddOnContentVersionErrorEv", "add-on content version mismatch error applet; the host only logs it", void, h_err_AocVer, void) { DM_APPLET("error"); LOG("game asks to show an error: add-on content version mismatch"); }
HLE_FORCE_BIG("_ZN2nn3err39ShowUnacceptableApplicationVersionErrorEv", "game version mismatch error applet; the host only logs it", void, h_err_AppVer, void) { DM_APPLET("error"); LOG("game asks to show an error: game version mismatch"); }
// Pokémon Legends: Z-A (SDK 19): the application's own error screen (an error code number and two messages in the argument) goes through the error applet as well
HLE_FORCE_BIG("_ZN2nn3err20ShowApplicationErrorERKNS0_19ApplicationErrorArgE", "application error applet; the host only logs it", void, h_err_ShowApp, const void *arg) { DM_APPLET("error"); (void)arg; LOG("game asks to show an application error (ApplicationErrorArg)"); }
// Pokémon Sword (SDK 7.3.2): the error applet's network service form, after a failed online call
HLE_FORCE_BIG("_ZN2nn3err23ShowNetworkServiceErrorENS0_9ErrorCodeE", "network service error applet; the host only logs it", void, h_err_ShowNet, uint64_t code) { DM_APPLET("error"); LOG("game asks to show a network service error: %04u-%04u", (unsigned)(code & 0xffffffff), (unsigned)(code >> 32)); }

// ---------- pdm: the system's play log ----------
// Pokémon Sword asks at boot how often this user has launched two other games (main+0xc88074, one ID each call, 0x18 bytes {application ID, play time, launch count} per entry; the result is
// not read, a launch count of at least 1 is): the host keeps no play log, so every one was never played. The SDK's own call opens the pdm service (null read at sdk+0x336ccc)
HLE_FORCE("_ZN2nn3pdm30QueryApplicationPlayStatisticsEPNS0_25ApplicationPlayStatisticsERKNS_7account3UidEPKNS_13ApplicationIdEi", "play statistics of other games: never played (the host keeps no play log)",
          Result, h_pdm_QueryStats, uint64_t *out, const void *uid, const uint64_t *ids, int n) {
    (void)uid; for (int i = 0; out && ids && i < n; i++) { out[3 * i] = ids[i]; out[3 * i + 1] = 0; out[3 * i + 2] = 0; }
    return RES_OK;
}
// the overload without a user, which returns how many entries it wrote. PICROSS S4 to S9 (SDK 13.3.2, Unity 2019.4) ask it at boot for the earlier PICROSS S
// titles (a bonus for their saves) and crashed on the SDK's null pdm session (QueryApplicationPlayStatistics+0xb4, sdk+0x387124 on S4 1.4.2). Every one was never played, as above
HLE_FORCE("_ZN2nn3pdm30QueryApplicationPlayStatisticsEPNS0_25ApplicationPlayStatisticsEPKNS_13ApplicationIdEi", "play statistics of other games, no user: never played",
          int, h_pdm_QueryStatsAny, uint64_t *out, const uint64_t *ids, int n) {
    int i = 0; for (; out && ids && i < n; i++) { out[3 * i] = ids[i]; out[3 * i + 1] = 0; out[3 * i + 2] = 0; }
    return i;
}

// ---------- web: web page applet (online lobby). Unavailable ----------
HLE_FORCE("_ZN2nn3web13ShowLobbyPageEPNS0_20LobbyPageReturnValueERKNS0_16ShowLobbyPageArgE", "online lobby web applet (cut)", Result, h_web_Lobby, void *rv, const void *arg) { (void)rv; (void)arg; LOG("web::ShowLobbyPage (cut)"); return RES_FAIL; }
// Tears of the Kingdom imports the general web page applet too (the game constructs the return value itself, so it stays as constructed)
HLE_FORCE("_ZN2nn3web11ShowWebPageEPNS0_18WebPageReturnValueERKNS0_14ShowWebPageArgE", "web page applet (cut)", Result, h_web_Page, void *rv, const void *arg) { (void)rv; (void)arg; LOG("web::ShowWebPage (cut)"); return RES_FAIL; }
// Octopath Traveler 0 imports the offline HTML page applet too (pages shipped in the game's HTML document NCA, which the host does not extract).
// BioShock Infinite (SDK 9.3.1) shows two offline EULA/privacy pages at boot and loops until ShowOfflineHtmlPage returns RES_OK with OfflineExitReason == 4 (CallbackUrlReached, offset 0 in OfflineHtmlPageReturnValue).
HLE_FORCE("_ZN2nn3web19ShowOfflineHtmlPageEPNS0_26OfflineHtmlPageReturnValueERKNS0_22ShowOfflineHtmlPageArgE", "offline HTML page applet (auto-accepted)", Result, h_web_Offline, void *rv, const void *arg) {
    (void)arg;
    if (rv) *(uint32_t *)rv = 4; // OfflineExitReason::CallbackUrlReached
    LOG("web::ShowOfflineHtmlPage (auto-accepted)");
    return RES_OK;
}

// A persistent offline page session (nn::web::OfflineWebSession, SDK 9+): Super Mario Sunshine in Super Mario 3D All-Stars (010049900F546002) starts one at boot for its
// collection's menu (StardustMenu, an HTML page of the collection's launcher over the game; not the game's own pause menu) and crashed in the SDK's Start on the missing applet service (sdk+0x140784, a null read).
// No page is shown: the session starts with an event that never fires; when that menu opens the game polls TryReceiveContentMessage until the page speaks, shows it, sends
// "appear" and waits for it to close, then reads the exit reason (2: hard exit) and the last URL (http://localhost/return_to_launcher: back to the launcher;
// any other: back to the game, the URL's query its camera settings). Here the page answers at once and closes with BackPressed and no URL: the menu closes at once.
static _Alignas(16) uint8_t g_ev_web[0x100];
HLE_FORCE("_ZN2nn3web17OfflineWebSession10InitializeEPvm", "offline page session init: no applet, nothing to set up", Result, h_webs_Init, void *self, void *buf, size_t n) {
    (void)self; (void)buf; (void)n; return RES_OK;
}
HLE_FORCE("_ZN2nn3web17OfflineWebSession5StartEPPNS_2os15SystemEventTypeERKNS0_22ShowOfflineHtmlPageArgE", "offline page session start: no page; an event that never fires",
          Result, h_webs_Start, void *self, void **ev, const void *arg) {
    (void)self; (void)arg;
    static int bound; if (!bound) { hle_bind_system_event(g_ev_web, 0); bound = 1; }
    if (ev) *ev = g_ev_web;
    LOG("web::OfflineWebSession::Start (no page: the session stands in, the collection's menu closes at once)");
    return RES_OK;
}
HLE_FORCE("_ZN2nn3web17OfflineWebSession24TryReceiveContentMessageEPmPcm", "offline page session: an empty message at once (the page is 'ready')",
          int, h_webs_Recv, void *self, size_t *got, char *buf, size_t n) { (void)self; if (got) *got = 0; if (buf && n) buf[0] = 0; return 1; }
HLE_FORCE("_ZN2nn3web17OfflineWebSession21TrySendContentMessageEPKcm", "offline page session: message taken, nothing shown", int, h_webs_Send, void *self, const char *m, size_t n) {
    (void)self; (void)m; (void)n; return 1;
}
HLE_FORCE("_ZN2nn3web17OfflineWebSession6AppearEv", "offline page session: nothing shown", Result, h_webs_Appear, void *self) { (void)self; return RES_OK; }
HLE_FORCE("_ZN2nn3web17OfflineWebSession11WaitForExitEPNS0_26OfflineHtmlPageReturnValueE", "offline page session: closed at once with BackPressed and no URL",
          Result, h_webs_Wait, void *self, void *rv) {
    (void)self;
    if (rv) *(uint32_t *)rv = 1;   // OfflineExitReason::BackPressed; the last URL stays the constructed empty string
    LOG("web::OfflineWebSession::WaitForExit (no page: closed, back to the game)");
    return RES_OK;
}
HLE_FORCE("_ZNK2nn3web17OfflineWebSession16NeedsWaitForExitEv", "offline page session: nothing to wait for", int, h_webs_Needs, const void *self) { (void)self; return 0; }
HLE_FORCE("_ZN2nn3web17OfflineWebSession11RequestExitEv", "offline page session: nothing to close", Result, h_webs_Exit, void *self) { (void)self; return RES_OK; }
HLE_FORCE("_ZN2nn3web17OfflineWebSession8FinalizeEv", "offline page session: nothing to free", void, h_webs_Fin, void *self) { (void)self; }

// ---------- C interface (nnsocket* / nnssl*): offline as well. The arguments are all in registers and the host does not look at them ----------
HLE_FORCE("nnsocketAccept", "offline (cut)", int, h_c_sk_Accept, void) { return -1; }
HLE_FORCE("nnsocketListen", "offline (cut)", int, h_c_sk_Listen, void) { return -1; }
HLE_FORCE("nnsocketRecvMsg", "offline (cut)", int, h_c_sk_RecvMsg, void) { return -1; }
HLE_FORCE("nnsocketSendMsg", "offline (cut)", int, h_c_sk_SendMsg, void) { return -1; }
HLE_FORCE("nnsocketShutdown", "offline (cut); a co-op datagram socket succeeds, as nn::socket::Shutdown", int, h_c_sk_Shutdown, int s, int how) { (void)how; if (dm_coop_vfd(s)) return 0; return -1; }
HLE_FORCE("nnsocketGetAddrInfoWithOptions", "name resolution with resolver options (cut): EAI_FAIL", int, h_c_sk_GaiOpt, const char *h, const char *s, const void *hint, void **res, const void *o, unsigned long n) { (void)h; (void)s; (void)hint; (void)o; (void)n; if (res) *res = NULL; return SK_EAI_FAIL; }
HLE_FORCE("nnsocketGetAddrInfo", "name resolution (cut): EAI_FAIL", int, h_c_sk_Gai, const char *h, const char *s, const void *hint, void **res) { (void)h; (void)s; (void)hint; if (res) *res = NULL; return SK_EAI_FAIL; }
HLE_FORCE("nnsocketFreeAddrInfo", "pairs with GetAddrInfo (cut)", void, h_c_sk_FreeAi, void *ai) { (void)ai; }
HLE_FORCE("nnsocketGAIStrError", "resolver error text", const char *, h_c_sk_GaiStr, int e) { (void)e; return "network unavailable"; }

// ---------- bcat: news / data delivered from the server (Super Mario Odyssey). Initialize talks to the bcat service (an SDK abort without it); mounting the delivery cache fails,
// which the game treats as "nothing delivered" (main+0x6c9258: a failure skips the read unless the caller asked for an error dialog, which only logs here). Syncing needs the network, which nifm reports unavailable ----------
HLE_FORCE("_ZN2nn4bcat10InitializeEv", "data delivery init (connects to the bcat service); the host has none, no-op", void, h_bcat_Init, void) {}
HLE_FORCE("_ZN2nn4bcat25MountDeliveryCacheStorageEv", "mount delivery cache: no delivery data, fails", Result, h_bcat_Mount, void) { return RES_FAIL; }
HLE_FORCE("_ZN2nn4bcat27UnmountDeliveryCacheStorageEv", "unmount delivery cache", void, h_bcat_Unmount, void) {}

// ---------- album: the capture album (Monster Hunter Rise saves its own photo-mode pictures there). Initialize connects to the capture service (capsrv, an abort in sm::Initialize at the start of
// nnMain, main+0x6bc5478); the host has no album, so saving fails and showing it does nothing. GetImageWidth / GetImageHeight only compute and keep running in the SDK ----------
HLE_FORCE("_ZN2nn5album10InitializeEv", "capture album init (capsrv); the host has no album, no-op", void, h_album_Init, void) {}
HLE_FORCE("_ZN2nn5album8FinalizeEv", "capture album", void, h_album_Fini, void) {}
HLE_FORCE("_ZN2nn5album14SaveScreenshotEPKvmNS0_9ImageSizeENS0_16ImageOrientationENS0_17AlbumReportOptionE", "save a picture to the album: no album, fails", Result, h_album_Save,
          const void *p, size_t n, int size, int orient, int report) { (void)p; (void)n; (void)size; (void)orient; (void)report; LOG("album::SaveScreenshot (no album)"); return RES_FAIL; }
// The SDK 7 overload, without an orientation (DRAGON QUEST XI S)
HLE_FORCE("_ZN2nn5album14SaveScreenshotEPKvmNS0_9ImageSizeENS0_17AlbumReportOptionE", "save a picture to the album: no album, fails", Result, h_album_Save7,
          const void *p, size_t n, int size, int report) { (void)p; (void)n; (void)size; (void)report; LOG("album::SaveScreenshot (no album)"); return RES_FAIL; }
HLE_FORCE("_ZN2nn5album22SaveAndShareScreenshotEPKvmNS0_9ImageSizeENS0_16ImageOrientationENS0_17AlbumReportOptionERKNS_7account3UidEPKc", "save and share a picture: no album, fails", Result, h_album_Share,
          const void *p, size_t n, int size, int orient, int report, const void *uid, const char *text) { (void)p; (void)n; (void)size; (void)orient; (void)report; (void)uid; (void)text; return RES_FAIL; }
// The SDK 20 overload that hands back a share ID, and the URL of the last post (Animal Crossing: New Horizons 3.0.3)
HLE_FORCE("_ZN2nn5album22SaveAndShareScreenshotEPNS0_7ShareIdEPKvmNS0_9ImageSizeENS0_17AlbumReportOptionERKNS_7account3UidEPKc", "save and share a picture: no album, fails", Result, h_album_ShareId,
          void *id, const void *p, size_t n, int size, int report, const void *uid, const char *text) { (void)id; (void)p; (void)n; (void)size; (void)report; (void)uid; (void)text; return RES_FAIL; }
HLE_FORCE("_ZN2nn5album21GetSharePostedLastUrlEPcmRKNS0_7ShareIdE", "URL of the last shared post: nothing was shared, fails", Result, h_album_ShareUrl, char *url, size_t n, const void *id) {
    (void)id; if (url && n) url[0] = 0; return RES_FAIL; }
HLE_FORCE("_ZN2nn5album14ShowAlbumFilesEv", "album applet: not shown", Result, h_album_Show, void) { return RES_FAIL; }
// Pokémon Legends: Z-A (SDK 19): a screenshot of the current frame, taken by the capture service
HLE_FORCE("_ZN2nn5album21SaveCurrentScreenshotENS0_17AlbumReportOptionE", "screenshot of the current frame (capsrv): no album, fails", Result, h_album_SaveCur, int report) { (void)report; LOG("album::SaveCurrentScreenshot (no album)"); return RES_FAIL; }
