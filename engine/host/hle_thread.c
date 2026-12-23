//          0x10 GetCurrentProcessorNumber 0x25 GetThreadId 0x19 CancelSynchronization
// Thread and synchronization SVCs of the Horizon kernel, implemented natively: each guest thread = one host pthread, running on the guest stack given by the SDK.
// The SDK's nn::os runs as is; only the "kernel" underneath it is replaced by the host:
//   Threads    0x08 CreateThread 0x09 StartThread 0x0A ExitThread 0x0B SleepThread 0x0C/0x0D priority 0x0E/0x0F core mask
//              0x10 GetCurrentProcessorNumber 0x25 GetThreadId 0x19 CancelSynchronization
//   Locks      0x1A ArbitrateLock 0x1B ArbitrateUnlock (tag word = owner handle | 0x40000000 has waiters)
//   Condition  0x1C WaitProcessWideKeyAtomic 0x1D SignalProcessWideKey
//   Address    0x34 WaitForAddress 0x35 SignalToAddress
//   Events     0x45 CreateEvent 0x11 SignalEvent 0x12 ClearEvent 0x17 ResetSignal 0x18 WaitSynchronization 0x16 CloseHandle
// Semantics follow the public Horizon kernel behavior (KConditionVariable / KAddressArbiter / KSynchronization of Atmosphère mesosphère).
// All waits hang on one global lock G, with one condition variable per thread; correctness first, performance to be measured later.
#include "dm.h"
#include <errno.h>
#include <sched.h>
#include <signal.h>
#include <sys/mman.h>
#include <time.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdatomic.h>

#define R_TIMEOUT     0xEA01u   // Kernel module 1, description 117
#define R_CANCELLED   0xEC01u   // 118
#define R_BAD_HANDLE  0xE401u   // 114
#define R_BAD_STATE   0xFA01u   // 125
#define R_OUT_OF_RES  0xCE01u   // 103
#define R_BAD_CORE    0xE201u   // 113 InvalidCoreId
#define R_BAD_COMBO   0xE801u   // 116 InvalidCombination
#define PROC_CORES    7ull      // the process's cores, as GetInfo CoreMask reports them (hle_svc.c)
#define WAITERS_BIT   0x40000000u
#define H_CUR_THREAD  0xFFFF8000u

enum { O_FREE, O_THREAD, O_EVENT_R, O_EVENT_W };
// Service-layer SystemEvent bindings (see hle_bind_system_event): guest SystemEventType address → the write-end handle of its kernel event.
// An entry lives as long as that handle: CloseHandle on it removes the entry (se_unbind), so a SystemEvent destroyed and created again at the same address gets a new kernel event.
// Entries used to stay forever: the second bind returned early, the new event was never created and signals went to the closed handle (or to whatever event reused its number).
// Lock order: G, then g_se_lock (nothing takes G while holding g_se_lock)
static struct { void *ev; uint32_t wh; uint64_t id; } g_se[512];
static int g_nse;
static uint64_t g_next_se_id = 1;   // g_se_lock: binding identity survives neither address nor handle reuse
static pthread_mutex_t g_se_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t se_find(void *ev) {   // caller holds g_se_lock
    for (int i = 0; i < g_nse; i++) if (g_se[i].ev == ev) return g_se[i].wh;
    return 0;
}
static void se_unbind(uint32_t wh) {   // caller holds G
    pthread_mutex_lock(&g_se_lock);
    for (int i = 0; i < g_nse; ) if (g_se[i].wh == wh) g_se[i] = g_se[--g_nse]; else i++;
    pthread_mutex_unlock(&g_se_lock);
}
typedef struct event { int signaled; int refs; } event_t;
typedef struct thr {
    uint32_t handle; uint64_t id;
    uint64_t entry, arg, stack_top; int prio, core; uint64_t mask;
    uint64_t born_ns, exit_ns; uint32_t born_tick, exit_tick;   // Time of creation / exit and the game tick at that time (for the state dump: did the job worker exit before the stall)
    int started, entered, exited, cancel;   // entered: its pthread has been dispatched and goes on to guest code
    pthread_t pt; pthread_cond_t cv;
    // Current wait: kind 0=none 1=lock 2=condition 3=address 4=synchronization object
    int wkind, woke; uint64_t waddr, wkey; uint32_t wtag; int64_t wres;
    _Atomic int sleeping;      // inside SleepThread's timed sleep (not runnable; used by dm_yield_to_core_peers)
    int yield_pending;         // this caller woke a higher-priority thread pinned to its core: hand off before returning to guest code
    _Atomic uint64_t hand_epoch;   // this thread's current handoff: threads it makes runnable belong to it until its next thread SVC returns (svc_thread)
    struct thr *start_by; uint64_t start_epoch;   // the lower-priority thread on this core whose StartThread holds for this thread, and that handoff (dm_thread_service_request)
    struct { struct thr *by; uint64_t epoch; } hand[4]; int nhand;   // the handoffs this thread was made runnable for (its waker's, then those the waker belonged to), until it blocks (note_runnable / hand_leave)
    // non-blocking wake SVC tracking for save-mount requests (dm_thread_save_request, #299)
    struct thr *_Atomic wake_by; uint64_t wake_epoch, wake_svc_gen; int wake_in_svc;
    _Atomic uint64_t svc_gen, hand_epoch_ns;
    int wake_ts_pending;

    _Atomic int *host_work;    // points at the thread's dm_host_work (registered when the thread starts)
    int native_wait;          // nesting depth of a blocking native HLE wait (G held)
    uint64_t spin_skip, spin_skip_ns;   // the lock address whose last spin ended early, and when: the next ArbitrateLock on it soon after waits in the queue (lock_spin)
    _Atomic int preempt_req;   // core lock: a higher-priority thread of its core waits (on_preempt_sig)
    int clk;                   // core lock: the core whose lock this thread holds while it runs guest code (core_lock_take), -1 none
    int host_owned;            // a guest thread the host created itself (dm_guest_thread_spawn): it waits in host code and is not one of the game's threads
    uint64_t wseq;             // Sequence number of wait registration: at equal priority first come, first woken (same order as the Horizon kernel's KThread wait tree)
    struct thr *next;          // Wait chain
    struct thr *all;           // All-threads chain (for the state dump)
    int last_svc; uint64_t last_lr;
    uint8_t svcs[8]; unsigned nsvcs;   // the last eight SVCs of any kind, for the crash dump's thread line (svc_thread_crashed)
    int pins;                  // SetThreadActivity waits on pcv: until it is done neither CloseHandle nor the exit frees the object (under G)
    int closed;                // Handle closed: the object is freed only when this holds together with exited (Horizon: the thread object goes away with the last reference)
    uint64_t nsvc;             // SVC count (for the state dump)
    uint64_t nyield, nyield_seen, nbackoff, nbackoff_seen;   // Yields (SleepThread 0/-1/-2) and those the back-off turned into short sleeps, with both counts at the last power report (dm_yield_top)
    uint64_t nspin, nspin_seen, spin_site; const char *spin_mod;   // Spin wait passes (dm_spin_wait; those that yield count in nyield too) and where the last one was
    uint64_t srun_svc, srun_t0, spin_ret;     // Current spin wait: nsvc at its passes, when it began, when the last pass returned
    uint64_t yrun_svc, yrun_t0, yrun_sig, yrun_sig2, poll_ret;   // Current run of yields: nsvc of the last yield, when the run began, and the caller's x19–x28 at the last two yields (a run lasts while no other SVC comes between two yields and those registers match one of the last two, thr_yield); when the last yield or short timed-out wait returned (poll_wait_begin)
    uint64_t yrun_t0_y, ychk_ns; int ychk_idle;   // yrun_t0 when thr_yield began the run (not a short timed wait); when yield_others_idle last looked and what it found
    _Atomic uint64_t ypoll_until;   // this thread waits in a run of yields (or a spin gate) until about then: yield_others_idle does not count it as busy
    uint64_t lw_sig, lw_end, lw_per[4], lw_paced; unsigned lw_n;   // the last wait of 1 ms or more at a yield: its registers, when it ended, the last periods between such waits with the same registers (lw_n of them), the run last paced (yield_wait)
    plat_thread_t mport;       // Host thread (to get CPU time, to stop it for a dump)
    _Atomic int qos_pending;   // SetThreadPriority from another thread changed prio: the thread applies the new class at its next SVC (only a thread can set its own QoS)
    uint32_t qos;
    // Pausing (SetThreadActivity, used by IL2CPP's garbage collector to stop the world): pause_req = requested, paused = stopped; when stopped inside an SVC the context comes from the gate frame svc_regs (registered on SVC entry),
    // when stopped in guest code the signal handler saves it into ctx_*; pcv lets the requester wait for "stopped" and the paused thread wait for "resume"
    _Atomic int pause_req; int paused;
    int world;                 // this pause_req was set by dm_guest_stop_all (the companion runtime's stop of every game thread), not by the game's SetThreadActivity; under G
    uint64_t nat_sp;           // a stack address of this thread at its entry into the outermost native HLE wait (dm_thread_native_wait): dm_guest_stopped_in scans its stack from there; under G
    int nat_ctx_ok; uint64_t nat_fp, nat_lr, nat_pc, nat_x18, nat_x19_28[10];   // guest context captured at outermost native HLE wait entry for GetThreadContext3; under G
    uint64_t *_Atomic svc_regs; uint64_t svc_pc, svc_x18;   // svc_x18: the guest's x18 at SVC entry (its thread slot; the gate frame holds the Apple platform register)
    // SVC exit without G: bit 0 = inside an SVC, bit 1 = a pause was requested. The exit clears bit 0 with one compare-and-swap when bit 1 is clear, and takes G only otherwise;
    // the requester sets bit 1 and treats the thread as stopped only if bit 0 was set, so a thread it counts as stopped in an SVC cannot leave the SVC without G (svc_regs stays valid for GetThreadContext3)
    _Atomic int svc_state;
    const uint32_t *whs; int whn;   // WaitSynchronization's handle array (guest memory, valid while the thread waits there): a signal wakes only waiters that hold the signalled object
    int ctx_ok; uint64_t ctx_x[29], ctx_fp, ctx_lr, ctx_sp, ctx_pc; uint32_t ctx_pstate, ctx_fpcr, ctx_fpsr; __uint128_t ctx_v[32];
    pthread_cond_t pcv;
    uint32_t woke_by;          // the guest thread whose wake() ended the current wait (its handle; 0 = a host thread or a timeout)
    uint64_t gw_ns, gw_max_ns; uint32_t gw_max_by; int gw_max_kind;
    uint64_t gsl_ns, gnat_ns, gnat_t0;   // time in SleepThread's sleeps and in native HLE waits (dm_thread_native_wait) since the last dm_guest_wait_take   // time blocked in guest waits since the last dm_guest_wait_take, and the longest one (who ended it, its kind)
    // for the state dump of a frozen game (svc_thread_dump), nothing here decides anything. w_t0 / w_ns: when the current guest wait began and its timeout
    // (block); w_dur: how long the last one lasted; held_by: the thread this one's same-core handoff is waiting for (dm_yield_to_core_peers); nmade: threads this one's
    // SVCs woke or moved to a mutex's queue (wake, lock_acquire_for); hist: its last synchronisation SVCs (svc_thread), written by the thread itself
    uint64_t w_t0, w_dur; int64_t w_ns; uint32_t held_by, nmade;
    struct { uint64_t t, a0, a1, dur; uint32_t res, by; uint16_t svc, n; } hist[8]; unsigned nhist;

} thr_t;
static thr_t *g_all;
extern __thread _Atomic int dm_host_work;   // declared in hle.h too; defined in nvn_present.c
static _Atomic uint64_t g_preempt_n, g_preempt_ns;   // same-core handoffs: count and total wait (svc_thread)
static int g_core_preempt;   // also check already-runnable peers after every thread SVC (profile / DM_CORE_PREEMPT=1)
// DM_CORE_PREEMPT=lock (restart; experiment): the threads of one core take turns as on Horizon, where two threads of a core never run at the same moment and a running
// thread gives its core up only where it blocks. A guest thread whose affinity is one core holds that core's lock while it runs guest code: taken when it enters guest code and
// when an SVC returns, given up when an SVC is entered (the gate: where a thread blocks, sleeps or yields). Threads whose mask allows several cores run free. A native HLE wait
// gives it up too; the lock is taken again at the thread's next SVC exit (taking it at the wait's end would order it after the HLE's own mutex)
// A ticket lock (first come, first served): a thread that gives its core up at an SVC and takes it again on the way out queues behind the threads already waiting, as a
// yield hands the core to the others on Horizon. A plain mutex let the giver take it straight back: Xenoblade's resource_creater ran 100 ms on core 0 while the main thread waited
static int g_core_lock = -1;
// A thread of higher priority (a lower number) that waits for its core preempts the holder, as on Horizon: it signals the holder (SIGURG), whose handler, when the holder is
// in guest code, gives the core up and queues for it again. In host code (an HLE function, which may hold host locks) the holder is not stopped; the waiter signals again
static struct { pthread_mutex_t m; pthread_cond_t c; uint64_t next, serving; struct thr *owner; } g_core_lk[4] = {
    {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, 0, 0}, {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, 0, 0},
    {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, 0, 0}, {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, 0, 0}};
static uint64_t g_core_lock_end;   // the lock applies until then (DM_CORE_LOCK_SECS from the main thread's start, default 20; 0 = for good): Xenoblade's heap race is at boot, and the lock's waits cost 2-3 hitches of 70-100 ms in 5 min of play
static int core_preempt_env(void) { const char *e = getenv("DM_CORE_PREEMPT"); if (!e) return -1; return !strcmp(e, "lock") ? 2 : atoi(e); }   // DM_CORE_PREEMPT: 0 off, 1 the peer check, 2 or lock the core lock; -1 unset (the profile's core_preempt)
static int core_lock_on(void) { if (g_core_lock < 0) { int v = core_preempt_env(); g_core_lock = v >= 0 ? v == 2 : DM_GAME_CORE_PREEMPT == 2 || DM_GAME_CORE_PREEMPT == 3; } return g_core_lock; }   // the profile's core_preempt lock or lock_run, DM_CORE_PREEMPT overrides
static void core_lock_take(struct thr *t);
static void core_lock_give(struct thr *t);
// A departing peer can notify waiters in dm_yield_to_core_peers on its same-core handoff.
static int g_main_handoff_notify;
static pthread_cond_t g_main_handoff_cv;
static thr_t *g_main_handoff_peer;          // Kept for main thread inspection (t_peanuts_syncstress); under G.
static int g_handoff_waiters;               // Read and write only while holding G.
static _Atomic int g_handoff_waiters_a;     // Lock-free fast-path hint for SleepThread / yield backoff.
static void main_handoff_wait(thr_t *self, thr_t *peer);

static pthread_mutex_t G = PTHREAD_MUTEX_INITIALIZER;
#define MAX_H 4096
static struct { int type; void *obj; } g_h[MAX_H];
static pthread_key_t g_keythr;
static uint64_t g_next_id = 0x51;
static thr_t *g_wait;          // All waiting threads (lock / condition / address / synchronization)

static uint32_t h_new(int type, void *obj) {     // Caller holds G
    for (int i = 1; i < MAX_H; i++) if (!g_h[i].type) { g_h[i].type = type; g_h[i].obj = obj; return 0x1000 + i; }
    die("handle table full");
}
static void *h_peek(uint32_t h, int type) {      // Lookup only, no report
    if (h == H_CUR_THREAD && type == O_THREAD) return pthread_getspecific(g_keythr);
    unsigned i = h - 0x1000;
    if (i == 0 || i >= MAX_H || g_h[i].type != type) return NULL;
    return g_h[i].obj;
}
static void *h_get(uint32_t h, int type) {       // Reports if not found (a wrong handle is a real error)
    void *o = h_peek(h, type);
    if (!o) LOG("invalid handle %#x (wanted type %d)", h, type);
    return o;
}
static thr_t *cur(void) {
    thr_t *t = pthread_getspecific(g_keythr);
    if (!t) die("thread SVC called from a non-guest thread");
    return t;
}
// a resource the SDK leaves to Horizon's cores to keep apart (hle_fontll.c's font engines, peanuts-docs/reference/threads.md "Two threads of one core in a
//   font engine"): dm_core_excl_held says the calling thread holds one, dm_core_excl_release gives back what it holds. A thread blocks at its SVCs and in native HLE
//   waits (thr_svc_enter, dm_thread_native_wait), and on Horizon its core then runs another thread
__thread int dm_core_excl_held;
void (*dm_core_excl_release)(void);
uint64_t dm_thread_id_self(void) { thr_t *t = pthread_getspecific(g_keythr); return t ? t->id : 0; }

// Horizon's per-core priority ordering: a woken higher-priority thread pinned to
// the caller's core runs until it blocks before the signalling thread continues.
// See peanuts-docs/reference/threads.md, "Same-core wake handoffs", for the movie lifetime failure this prevents.
// svc_thread calls it after waking such a thread. Wait for guest blocking, not a host dispatch snapshot or a wall-clock deadline: neither establishes that the work has finished.
void dm_thread_mark_host(void) { thr_t *t = pthread_getspecific(g_keythr); if (t) { t->host_owned = 1; core_lock_give(t); } }   // core lock
// Holding G. wake() clears wkind before the pthread resumes; it must already count as runnable in that window, even if Mach still reports WAITING / STOPPED.
// Explicit host GPU work and contended native codec locks do not occupy a guest core. Ordinary host dispatch delays and HLE calls do, until a guest wait / sleep / exit or a service request (dm_thread_service_request) says otherwise.
static int thr_runnable(const thr_t *t) {
    // a thread held by a stop of all threads (world, dm_guest_stop_all) still counts as runnable: it has not blocked, and its waker is stopped with it. Counted
    // as blocked (as a thread the game itself paused is, rightly: Horizon does not schedule it), the waker of a same-core handoff found it "not runnable" during the stop,
    // ended the handoff, and after the resume ran game code beside the higher-priority thread it had woken (t_peanuts_syncstress.c, part 1, case 3)
    return !t->wkind && !t->sleeping && !t->native_wait && !(t->pause_req && !t->world) && !(t->host_work && *t->host_work);
}
// Holding G. Whether t was made runnable for self's current handoff (by self, or by a thread that was) and has not blocked since
static int thr_in_handoff(const thr_t *t, const thr_t *self) {
    for (int i = 0; i < t->nhand; i++) if (t->hand[i].by == self && t->hand[i].epoch == self->hand_epoch) return 1;
    return 0;
}
// Holding G. t blocked (a guest wait, a timed sleep, YieldToAnyThread): it gave its core back, so it no longer holds the threads whose handoff made it runnable
// Notify waiters in dm_yield_to_core_peers under G as a peer leaves the handoff or stops being runnable.
static void main_handoff_notify(thr_t *t) {
    if (g_main_handoff_peer == t) g_main_handoff_peer = NULL;
    if (g_handoff_waiters > 0) pthread_cond_broadcast(&g_main_handoff_cv);
}
static void handoff_notify_unlocked(thr_t *t) {
    if (!g_main_handoff_notify || !atomic_load_explicit(&g_handoff_waiters_a, memory_order_acquire)) return;
    pthread_mutex_lock(&G);
    main_handoff_notify(t);
    pthread_mutex_unlock(&G);
}
static void hand_leave(thr_t *t) {
    t->nhand = 0;
    t->start_by = NULL;
    atomic_store(&t->wake_by, NULL);   // clear wake_by on block (#299)
    main_handoff_notify(t);
}
// Connecting to a service takes the caller a few round trips, and threads it started on other cores run meanwhile. Mario Tennis Fever's boot stub builds its last decoder thread's arguments on its stack
// (main+0x97c), starts that thread and calls nn::ro::Initialize, then reuses the same stack slots for a string (main+0xa04): on Horizon the thread has read them long before. The host's Initialize
// returned at once, and the pthread started too late and read null (main+0x1dc0, once in a dozen boots on the Mac; nxnative b6dbb851). So this waits until the threads started so far have been
// dispatched into guest code, then for a round trip. As in dm_thread_service_request, it models a time; the bound is for a thread the host cannot run
#define SERVICE_CONNECT_WAIT_NS 50000000
void dm_thread_service_connect(void) {
    uint64_t end = now_ns() + SERVICE_CONNECT_WAIT_NS;
    for (;;) {
        int waiting = 0;
        pthread_mutex_lock(&G);
        for (thr_t *t = g_all; t; t = t->all) if (t->started && !t->entered && !t->exited && !t->host_owned) waiting = 1;
        pthread_mutex_unlock(&G);
        if (!waiting || now_ns() >= end) break;
        usleep(50);
    }
    usleep(200);
}
// A file system call is a request to fsp-srv on Horizon: svcSendSyncRequest blocks the caller until the service replies, and a lower-priority thread of its core runs meanwhile (ported from nxnative 411223c6).
// The host answers in the caller's own thread, so without this the caller never gives up its core and its waker stays held until it blocks or exits. Digimon Story Cyber Sleuth's
// save manager (main+0x16cdf0 and its neighbours) sets its busy flag after StartThread returns, and its priority-38 worker clears it last thing: on Horizon the worker's first request lets
// the priority-44 main thread set the flag long before the worker ends. Held until the worker exited, main set the flag afterwards, for good, and every later slot read was refused.
// The first request of a started thread also waits until its starter is back in guest code, then for about a service round trip; only that time gives this order on Horizon
// too. The wait is bounded: the starter may itself wait for a peer that needs this thread, and it is no error for this thread to go first
#define SERVICE_START_WAIT_NS 5000000
#define SERVICE_ROUND_TRIP_NS 200000
// native-wait pause context and enter/leave helpers.
// A thread blocked in a native HLE wait counts as paused for SetThreadActivity (SVC 0x32) and dm_guest_stop_all only when its guest context is exact:
// the wait was entered on the host big stack (an HLE_FORCE_BIG call), where dm_bigstack_enter saved the guest's x19..x28 at the guest call and
// dm_bigstack_guest_ctx gives them with the guest's sp, fp and return address (nat_ctx_ok). Registers read later inside C code would be the host's
// by the time GetThreadContext3 reads them, and IL2CPP's collector could miss a pointer held only in a callee-saved register, so other native waits
// are not reported paused: the pause signal is sent as before and stops the thread back in guest code. An exact waiter parks on pcv when it leaves
// the outermost wait until the pause ends.
__attribute__((weak)) int dm_bigstack_guest_ctx(uintptr_t cur_sp, uint64_t *sp_out, uint64_t *fp_out, uint64_t *lr_out, uint64_t x19_28[10]);
typedef struct { int ok; uint64_t sp, fp, lr, pc, x18, x19_28[10]; } nat_ctx_t;
static __attribute__((noinline)) void nat_ctx_capture(nat_ctx_t *c, void *caller_fp) {
    memset(c, 0, sizeof *c);
    uintptr_t cur_sp = (uintptr_t)caller_fp;
    if (dm_bigstack_guest_ctx && dm_bigstack_guest_ctx(cur_sp, &c->sp, &c->fp, &c->lr, c->x19_28)) {
        c->ok = 1; c->pc = c->lr; c->x18 = (uint64_t)(uintptr_t)dm_slot_get(18);
        return;
    }
    c->sp = (uint64_t)cur_sp;   // only where this thread's stack is (dm_guest_stopped_in), as before: no register context
}
static void nat_wait_enter_locked(thr_t *t, const nat_ctx_t *c) {   // holding G
    if (!t->native_wait++) {
        t->gnat_t0 = now_ns();
        t->nat_sp = c->sp; t->nat_fp = c->fp; t->nat_lr = c->lr; t->nat_pc = c->pc;
        t->nat_x18 = c->x18; memcpy(t->nat_x19_28, c->x19_28, sizeof t->nat_x19_28);
        t->nat_ctx_ok = c->ok;
    }
    hand_leave(t);
    if (t->nat_ctx_ok && t->pause_req && !t->paused) { t->paused = 1; pthread_cond_broadcast(&t->pcv); }
}
static void nat_wait_leave_locked(thr_t *t) {   // holding G; caller holds no other host mutex when leaving an exact outermost wait (nat_ctx_ok)
    if (!t->native_wait) die("unbalanced native HLE wait");
    if (t->native_wait == 1) {
        if (t->nat_ctx_ok) {
            while (t->pause_req) { t->paused = 1; pthread_cond_broadcast(&t->pcv); pthread_cond_wait(&t->pcv, &G); }
            if (!t->ctx_ok && !(atomic_load(&t->svc_state) & 1)) t->paused = 0;
        }
        t->native_wait = 0;
        t->nat_ctx_ok = 0;
        t->gnat_ns += now_ns() - t->gnat_t0;
    } else {
        t->native_wait--;
    }
}

void dm_thread_service_request(void) {
    thr_t *me = pthread_getspecific(g_keythr);
    if (!me) return;
    nat_ctx_t nc; nat_ctx_capture(&nc, __builtin_frame_address(0));
    pthread_mutex_lock(&G);
    if (!me->nhand) { pthread_mutex_unlock(&G); return; }
    thr_t *by = me->start_by; uint64_t epoch = me->start_epoch;
    thr_t *wby = atomic_load(&me->wake_by);   // non-save service_request must not consume wake_by (#299)
    nat_wait_enter_locked(me, &nc);   // calls hand_leave(me), marks native_wait and acknowledges a pending pause when exact
    me->start_by = by;   // thr_free clears it if the starter goes away during the wait
    atomic_store(&me->wake_by, wby);   // restored under G so thr_free still clears it if the waker exits (#299)
    uint64_t t0 = by ? now_ns() : 0; int back = 0;
    while (me->start_by && now_ns() - t0 < SERVICE_START_WAIT_NS) {
        if (atomic_load(&me->start_by->hand_epoch) != epoch) { back = 1; break; }
        pthread_mutex_unlock(&G);
        { struct timespec ts = {0, 50000}; nanosleep(&ts, 0); }
        pthread_mutex_lock(&G);
    }
    me->start_by = NULL; nat_wait_leave_locked(me);   // an exact wait waits out any pause before returning to guest code
    pthread_mutex_unlock(&G);
    if (back) { struct timespec ts = {0, SERVICE_ROUND_TRIP_NS}; nanosleep(&ts, 0); }
}
// save-mount requests wait for a woken save worker's waker to leave its non-blocking wake SVC (svc_gen when entered via thr_svc_enter, else hand_epoch),
//   plus enough of a 200 us window for the caller to publish its busy state (#299). Bound is 200 ms here (SERVICE_START_WAIT_NS stays 5 ms for dm_thread_service_request)
//   because Android shader/scheduler preemptions of the waker inside 0x1B regularly exceed 15-40 ms while non-blocking wake SVCs always finish thr_svc_leave() once scheduled.
#define SAVE_WAKE_WAIT_NS 200000000ULL
static int waker_back(const thr_t *by, uint64_t epoch, uint64_t svc_gen, int in_svc) {
    return in_svc ? atomic_load(&by->svc_gen) != svc_gen : atomic_load(&by->hand_epoch) != epoch;
}
void dm_thread_save_request(void) {
    thr_t *me = pthread_getspecific(g_keythr);
    if (!me || !atomic_load(&me->wake_by)) return;
    core_lock_give(me);   // DM_CORE_LOCK: avoid waiting on a same-core waker blocked in thr_svc_leave -> core_lock_take
    nat_ctx_t nc; nat_ctx_capture(&nc, __builtin_frame_address(0));
    pthread_mutex_lock(&G);
    thr_t *by = atomic_load(&me->wake_by);
    if (!by) { pthread_mutex_unlock(&G); return; }
    uint64_t epoch = me->wake_epoch, sgen = me->wake_svc_gen;
    int in_svc = me->wake_in_svc;
    atomic_store(&me->wake_by, NULL);
    int moved = waker_back(by, epoch, sgen, in_svc), waited = 0;
    if (!moved) {
        waited = 1;
        nat_wait_enter_locked(me, &nc);
        atomic_store(&me->wake_by, by);   // thr_free clears it if the waker exits during the wait
        uint64_t t0 = now_ns();
        while (atomic_load(&me->wake_by) && now_ns() - t0 < SAVE_WAKE_WAIT_NS) {
            thr_t *w = atomic_load(&me->wake_by);
            if (w && waker_back(w, epoch, sgen, in_svc)) { moved = 1; break; }
            pthread_mutex_unlock(&G);
            { struct timespec ts = {0, 50000}; nanosleep(&ts, 0); }
            pthread_mutex_lock(&G);
        }
        atomic_store(&me->wake_by, NULL);
        nat_wait_leave_locked(me);
    }
    uint64_t ret_ns = (moved && !waited) ? atomic_load(&by->hand_epoch_ns) : 0;
    pthread_mutex_unlock(&G);
    if (!moved) return;
    uint64_t wait_ns = SERVICE_ROUND_TRIP_NS;
    if (!waited) {
        uint64_t now = now_ns(), age = (ret_ns && now > ret_ns) ? now - ret_ns : 0;
        if (age >= SERVICE_ROUND_TRIP_NS) return;
        wait_ns -= age;
    }
    struct timespec ts = {0, (long)wait_ns};
    nanosleep(&ts, 0);
}

// A native HLE condition wait is a guest blocking boundary, like a kernel wait.
// enter with 1 before waiting and balance with 0 without holding the HLE's
// condition mutex (a thread paused while waiting on the big stack parks in dm_thread_native_wait(0)
// until resumed). On return it is runnable before it goes back to guest code.
void dm_thread_native_wait(int entering) {
    thr_t *t = pthread_getspecific(g_keythr);
    if (!t) return;
    // capture the exact guest context on entry (big stack only), acknowledge a pending pause, and wait out any active pause on outermost exit
    if (entering) {
        if (dm_core_excl_held && dm_core_excl_release) dm_core_excl_release();   // it blocks (dm_core_excl_held above); before G, which the release does not take
        core_lock_give(t);   // core lock (taken again at the next SVC exit)
        nat_ctx_t nc; nat_ctx_capture(&nc, __builtin_frame_address(0));
        pthread_mutex_lock(&G);
        nat_wait_enter_locked(t, &nc);
        pthread_mutex_unlock(&G);
    } else {
        pthread_mutex_lock(&G);
        nat_wait_leave_locked(t);
        pthread_mutex_unlock(&G);
    }

}

// OBS_GUEST_LOCK: a lock the game's own code lacks, around a function two of its threads run at once. Observation gates on the function's entry (enter) and on the
// instruction before its one return (leave) take and give back one of these recursive locks (the profile's patches.tsv obs rows, keyed by the game's build). Waiting for it is a native HLE wait,
// so the host's handoffs and the collector's pause count the thread as blocked. Ori and the Will of the Wisps (Unity 2018.4): the main thread (core 0) and
// UnityGfxDeviceWorker (core 1) both insert into the NVN device's sorted registry with no lock (peanuts-docs/reference/threads.md "Two threads of a Unity NVN device")
enum { NGUEST_LOCK = 16 };
static pthread_mutex_t g_guest_lock[NGUEST_LOCK];
static void guest_lock_init(void) {
    pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    for (int i = 0; i < NGUEST_LOCK; i++) pthread_mutex_init(&g_guest_lock[i], &a);
    pthread_mutexattr_destroy(&a);
}
static void guest_lock(uint64_t *regs, int param) {
    (void)regs;
    static pthread_once_t once = PTHREAD_ONCE_INIT; pthread_once(&once, guest_lock_init);
    pthread_mutex_t *m = &g_guest_lock[(param >> 1) % NGUEST_LOCK];
    if (param & 1) { pthread_mutex_unlock(m); return; }
    if (!pthread_mutex_trylock(m)) return;
    dm_thread_native_wait(1); pthread_mutex_lock(m); dm_thread_native_wait(0);
}
__attribute__((constructor)) static void guest_lock_attach(void) { gate_obs_set(OBS_GUEST_LOCK, guest_lock); }

// The peers a handoff waits for are the ones it made runnable, not every runnable higher-priority thread of the core. The host runs a
// lower-priority thread beside busy higher-priority threads of its core all the time (it has no per-core scheduler; core_preempt aside),
// and waiting for those threads at a wake had no bound: Tears of the Kingdom's BootupBackgroundWorkThread (priority 58) waited at each
// wake for its core's busy loaders and workers (issue #247: black screen, no texture loaded), and Donkey Kong Country: Tropical Freeze's
// priority-58 job thread for threads that poll with short sleeps (issue #259). all = 1 (core_preempt): every runnable higher-priority peer
// A caller whose affinity mask allows another core does not wait: Horizon's scheduler moves a preempted thread to another core of its mask that runs nothing of higher
// priority (Mesosphere's KScheduler migrates suggested threads), and the host never counts peers the wake did not make runnable as busy. Batman: Arkham Knight's job workers
// (priority 43, mask 0x5) finish a job and signal the main thread (priority 29, core 0), which then spin-waits for the next two jobs it hands them; waiting for it to block
// left both workers in this loop for good, and the game stopped presenting as New Story loaded
int dm_yield_to_core_peers(int all) {
    thr_t *self = pthread_getspecific(g_keythr); if (!self) return 0;
    uint64_t bit = 1ull << (self->core & 63); int waited = 0;
    if (self->mask & ~bit) return 0;
    for (;;) {
        thr_t *peer = NULL;
        pthread_mutex_lock(&G);
        for (thr_t *t = g_all; t && !peer; t = t->all)
            if (t != self && t->started && !t->exited && !t->host_owned && t->mask == bit && t->prio < self->prio && thr_runnable(t) && (all || thr_in_handoff(t, self))) peer = t;
        self->held_by = peer ? peer->handle : 0;   // held_by, for the state dump
        if (!peer) {
            pthread_mutex_unlock(&G);
            return waited;
        }
        if (g_main_handoff_notify && !all) {
            main_handoff_wait(self, peer);
            pthread_mutex_unlock(&G);
        } else {
            pthread_mutex_unlock(&G);
            struct timespec ts = {0, 50000};
            nanosleep(&ts, 0);
        }
        waited = 1;
    }
}
// Take a host lock that an HLE call holds while it runs guest code. A guest thread waiting for it is in a native HLE wait (dm_thread_native_wait), blocked as it would be
// on the guest-visible lock the SDK's own code uses there, so it does not hold a same-core handoff: Kirby and the Forgotten Land's guide movies froze the game when the movie decoder's decode lock was held across the
// "input available" SignalEvent, the signal woke the priority-44 movie threads of core 0, and the signaller (a priority-46 job worker) waited for its woken input thread,
// which was itself waiting for that lock (hle_movie.c md_pump)
void dm_host_lock(pthread_mutex_t *m) {
    if (!pthread_mutex_trylock(m)) return;
    // if paused while waiting for m on the big stack (exact context), drop m before parking for resume and re-acquire once resumed
    for (;;) {
        dm_thread_native_wait(1);
        pthread_mutex_lock(m);
        thr_t *t = pthread_getspecific(g_keythr);
        if (!t) return;
        pthread_mutex_lock(&G);
        if (t->native_wait == 1 && t->nat_ctx_ok && t->pause_req) {
            pthread_mutex_unlock(&G);
            pthread_mutex_unlock(m);
            dm_thread_native_wait(0);
            continue;
        }
        nat_wait_leave_locked(t);
        pthread_mutex_unlock(&G);
        return;
    }

}

// ---------- Wait primitives (called holding G) ----------
static void wait_unlink(thr_t *t) {
    for (thr_t **p = &g_wait; *p; p = &(*p)->next) if (*p == t) { *p = t->next; break; }
    t->next = NULL;
}
// Pick a waiter in kernel order: numerically lower priority first, at equal priority the earlier registered first (holding G). kind 1 matches by lock address, 2 by condition key, 3 by address
static uint64_t g_wseq;
static thr_t *pick(int kind, uint64_t a) {
    thr_t *b = NULL;
    for (thr_t *t = g_wait; t; t = t->next) {
        if (t->wkind != kind || (kind == 2 ? t->wkey : t->waddr) != a) continue;
        if (!b || t->prio < b->prio || (t->prio == b->prio && t->wseq < b->wseq)) b = t;
    }
    return b;
}
// Holding G. Starting a thread makes it runnable just as waking a waiter does;
// neither operation promises that an equal-priority or other-core peer has run.
// t joins the waker's current handoff and those the waker is part of: Metroid Dread's main thread (priority 44) waits for its movie dispatcher (30),
// and for the worker (30) the dispatcher wakes in turn, though the dispatcher's wake of an equal-priority thread is no handoff of its own
static void note_runnable(thr_t *t) {
    thr_t *self = pthread_getspecific(g_keythr);
    t->nhand = 0;
    if (!self || self == t || t->host_owned) return;
    t->hand[t->nhand].by = self; t->hand[t->nhand++].epoch = self->hand_epoch;
    for (int i = 0; i < self->nhand && t->nhand < 4; i++)
        if (self->hand[i].by != t && self->hand[i].by->hand_epoch == self->hand[i].epoch) t->hand[t->nhand++] = self->hand[i];   // only handoffs still in progress
    if (t->prio < self->prio && t->mask == 1ull << (self->core & 63) && !(self->mask & ~t->mask)) self->yield_pending = 1;   // a waker that can run on another core is not held (dm_yield_to_core_peers)
}
static __thread int g_in_wake_svc;   // non-blocking wake SVCs only (0x11, 0x1B, 0x1D, 0x35) (#299)
static void wake(thr_t *t, int64_t res) {
    { thr_t *self = pthread_getspecific(g_keythr); t->woke_by = self ? self->handle : 0; if (self) self->nmade++;   // nmade, for the state dump
      // save-mount wake tracking (#299)
      if (g_in_wake_svc && self && self != t && !t->host_owned) {
          atomic_store(&t->wake_by, self); t->wake_epoch = atomic_load(&self->hand_epoch);
          t->wake_svc_gen = atomic_load(&self->svc_gen); t->wake_in_svc = (atomic_load(&self->svc_state) & 1) != 0;
          self->wake_ts_pending = 1;
      }

    }
    wait_unlink(t); t->wkind = 0; t->woke = 1; t->wres = res; pthread_cond_signal(&t->cv);
    note_runnable(t);
}
// a guest wait's timeout runs on the monotonic clock on Android. pthread_cond_timedwait takes its deadline on the wall clock unless the condition
// variable says otherwise, and Android's wall clock is set while a game runs (network time, the user): set back by an hour during a 2 ms TimedWait, the wait's
// timeout came an hour late; to a game that polls with timed waits that is a thread that never wakes (t_peanuts_syncstress.c, part 1, case 5). The thread's wait
// condition variable (cv) is made for CLOCK_MONOTONIC and block_wait takes its deadline there
#define WAIT_CLOCK CLOCK_MONOTONIC
static void wait_cv_init(pthread_cond_t *cv) { pthread_condattr_t a; pthread_condattr_init(&a); pthread_condattr_setclock(&a, WAIT_CLOCK); pthread_cond_init(cv, &a); pthread_condattr_destroy(&a); }
// Hold G so a departing peer cannot signal between the predicate check and the wait.
static void main_handoff_wait(thr_t *self, thr_t *peer) {
    struct timespec deadline;
    clock_gettime(WAIT_CLOCK, &deadline);
    // Recheck for runnable-state changes from affinity, pause or asynchronous host work.
    deadline.tv_nsec += 1000000;
    if (deadline.tv_nsec >= 1000000000) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000;
    }
    if (self->handle == 0x1001) g_main_handoff_peer = peer;
    g_handoff_waiters++;
    atomic_store_explicit(&g_handoff_waiters_a, g_handoff_waiters, memory_order_release);
    pthread_cond_timedwait(&g_main_handoff_cv, &G, &deadline);
    g_handoff_waiters--;
    atomic_store_explicit(&g_handoff_waiters_a, g_handoff_waiters, memory_order_release);
    if (self->handle == 0x1001 && g_main_handoff_peer == peer) g_main_handoff_peer = NULL;
}

// Suspend until woken or timed out (ns<0 infinite, 0 immediate timeout); returns wres or R_TIMEOUT
static int64_t block_wait(thr_t *t, int kind, int64_t ns);
static int64_t block(thr_t *t, int kind, int64_t ns) {
    t->wkind = kind; t->woke = 0; t->next = g_wait; g_wait = t; t->wseq = ++g_wseq;
    if (ns == 0) { wait_unlink(t); t->wkind = 0; return R_TIMEOUT; }
    // The time blocked, for the [longframe] line (dm_guest_wait_take): a frame whose presenting thread stood in a guest wait names the kind and the thread that ended it
    uint64_t t0 = now_ns(); t->woke_by = 0;
    t->w_t0 = t0; t->w_ns = ns;   // since when and with what timeout, for the state dump
    int64_t r = block_wait(t, kind, ns);
    uint64_t d = now_ns() - t0; t->gw_ns += d;
    t->w_dur += d;   // for the thread's SVC history (svc_thread)
    if (d > t->gw_max_ns) { t->gw_max_ns = d; t->gw_max_by = t->woke ? t->woke_by : 0; t->gw_max_kind = kind; }
    return r;
}
static int64_t block_wait(thr_t *t, int kind, int64_t ns) {
    (void)kind;
    hand_leave(t);
    struct timespec dl;
    int det_wait = ns > 0 && dm_detclock_enabled();
    uint64_t guest_deadline = det_wait ? guest_ns() + (uint64_t)ns : 0;
    if (ns > 0 && !det_wait) { clock_gettime(WAIT_CLOCK, &dl); dl.tv_sec += ns / 1000000000; dl.tv_nsec += ns % 1000000000;   // the clock of the thread's cv (WAIT_CLOCK above)
                  if (dl.tv_nsec >= 1000000000) { dl.tv_sec++; dl.tv_nsec -= 1000000000; } }
    while (!t->woke) {
        int rc;
        if (det_wait) {
            uint64_t now = guest_ns();
            if (now >= guest_deadline) { wait_unlink(t); t->wkind = 0; return R_TIMEOUT; }
            (void)(guest_deadline - now);
            rc = pthread_cond_wait(&t->cv, &G);
        } else rc = ns > 0 ? pthread_cond_timedwait(&t->cv, &G, &dl) : pthread_cond_wait(&t->cv, &G);
        if (rc == ETIMEDOUT && !t->woke && (!det_wait || guest_ns() >= guest_deadline)) { wait_unlink(t); t->wkind = 0; return R_TIMEOUT; }
    }
    return t->wres;
}

// ---------- Locks ----------
static inline uint32_t ld32(uint64_t a) { return __atomic_load_n((uint32_t *)a, __ATOMIC_SEQ_CST); }
static inline uint64_t ld64(uint64_t a) { return __atomic_load_n((uint64_t *)a, __ATOMIC_SEQ_CST); }
static inline void st32(uint64_t a, uint32_t v) { __atomic_store_n((uint32_t *)a, v, __ATOMIC_SEQ_CST); }
static inline int cas32(uint64_t a, uint32_t *exp, uint32_t v) { return __atomic_compare_exchange_n((uint32_t *)a, exp, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); }

// Release the lock at addr: hand it to the first thread waiting on it, or clear it to zero (holding G)
static void lock_handoff(uint64_t addr) {
    thr_t *w = pick(1, addr); int more = 0;
    if (!w) { st32(addr, 0); return; }
    for (thr_t *t = g_wait; t; t = t->next) if (t != w && t->wkind == 1 && t->waddr == addr) { more = 1; break; }
    st32(addr, w->wtag | (more ? WAITERS_BIT : 0));
    wake(w, 0);
}
// Make t take the lock at addr: if free, it gets it directly and is woken, otherwise set the waiters bit and turn into a lock wait (holding G)
static void lock_acquire_for(thr_t *t, uint64_t addr, uint32_t tag) {
    uint32_t v = ld32(addr);
    for (;;) {
        if (v == 0) { if (cas32(addr, &v, tag)) { wake(t, 0); return; } continue; }
        if (cas32(addr, &v, v | WAITERS_BIT)) break;
    }
    t->wkind = 1; t->waddr = addr; t->wtag = tag;      // Still in g_wait, changed to a lock wait
    t->wseq = ++g_wseq;                                  // The kernel inserts it anew into the lock owner's wait queue: at equal priority it goes after the existing lock waiters
    { thr_t *self = pthread_getspecific(g_keythr); if (self) self->nmade++; }   // a waiter moved to the mutex's queue counts for the signaller's SVC history too
}

// ArbitrateLock's short spin (PN_LOCK_SPIN=<µs>, off by default, at most 200; GitHub issue #392). On Horizon an unlock hands the lock to a waiter and
// the kernel switches to it at once; here the waiter sleeps on its condition variable, and every handoff costs a host wake-up. Threads that pass one lock back and
// forth queue up behind that: EA SPORTS FC 27's Job threads make 1,500-2,500 ArbitrateLock calls a second in a match, about 90 % of them sleep, with stalls of
// 200-340 ms. While the owner is on a core (in guest code or in a host call such as NVN), the caller watches the lock word; when it changes, the SVC returns 0
// without the lock and the SDK's lock loop reads the word again and retries (checked by disassembly in FC 27's and Kirby and the Forgotten Land's sdk). The owner
// word holds the owner's thread ID from SDK 22 on (thread.c guest_thread_set_id) and its handle before. Returns 1 when the word changed during the spin
__attribute__((weak)) uint64_t peanuts_lock_spin_ns(void) {   // (t_lockspin overrides it)
    static _Atomic int us = -1;
    int v = atomic_load_explicit(&us, memory_order_relaxed);
    if (v < 0) { const char *e = getenv("PN_LOCK_SPIN"); v = e && *e ? atoi(e) : 0; v = v < 0 ? 0 : v > 200 ? 200 : v;
                 int was = -1; if (atomic_compare_exchange_strong(&us, &was, v) && v) LOG("ArbitrateLock spin: up to %d µs while the owner runs (PN_LOCK_SPIN)", v); }
    return (uint64_t)v * 1000;
}
// How long a spin that ended early sends the thread's next ArbitrateLock on the same lock to the queue (the SDK's retry comes within microseconds; the host never sees
// a lock taken in user mode, so the skip runs out instead of waiting to be cleared)
__attribute__((weak)) uint64_t peanuts_lock_spin_skip_ns(void) { return 1000000; }   // (t_lockspin overrides it)
// The spin's counters, kept while PN_LOCK_SPIN is set at all (PN_LOCK_SPIN=0 counts without spinning, the "off" side of an A/B) and written to the log every 10 s as
// [lockspin] lines: ArbitrateLock calls, those that slept, spins, spins ended by the unlock, by the owner stopping, by the time limit, and the time spent spinning
enum { LS_CALLS, LS_SLEPT, LS_SPINS, LS_HITS, LS_STOPPED, LS_TIMEOUTS, LS_NS, LS_N };
static _Atomic uint64_t g_ls[LS_N];
void peanuts_lock_spin_counts(uint64_t out[LS_N]) { for (int i = 0; i < LS_N; i++) out[i] = atomic_load(&g_ls[i]); }   // (t_lockspin)
static int lock_spin_stats(uint64_t spin) {
    static _Atomic int set = -1;
    int v = atomic_load_explicit(&set, memory_order_relaxed);
    if (v < 0) { v = getenv("PN_LOCK_SPIN") != NULL; atomic_store(&set, v); }
    return v || spin;
}
static void lock_spin_report(uint64_t now) {
    static _Atomic uint64_t next; static uint64_t last[LS_N];
    uint64_t n = atomic_load(&next);
    if (!n) { atomic_compare_exchange_strong(&next, &n, now + 10000000000ull); return; }
    if (now < n || !atomic_compare_exchange_strong(&next, &n, now + 10000000000ull)) return;   // one thread writes each line
    uint64_t c[LS_N], d[LS_N]; peanuts_lock_spin_counts(c);
    for (int i = 0; i < LS_N; i++) { d[i] = c[i] - last[i]; last[i] = c[i]; }
    LOG("[lockspin] %.1f s: ArbitrateLock %llu calls, %llu slept; spins %llu: %llu ended by the unlock, %llu by the owner stopping, %llu timed out; %.1f ms spinning",
        (now - n + 10000000000ull) / 1e9, (unsigned long long)d[LS_CALLS], (unsigned long long)d[LS_SLEPT], (unsigned long long)d[LS_SPINS], (unsigned long long)d[LS_HITS],
        (unsigned long long)d[LS_STOPPED], (unsigned long long)d[LS_TIMEOUTS], d[LS_NS] / 1e6);
}
static inline void cpu_relax(void) {   // the unit tests build this file on x86 with __aarch64__ defined (Makefile PN_ASIF)
#if defined(__aarch64__) && !defined(__x86_64__)
    __asm__ volatile("yield");
#elif defined(__x86_64__)
    __asm__ volatile("pause");
#endif
}
// Holding G. The live thread that owns a lock word of this tag: by thread ID (SDK 22 on) or by handle (before). After about 4,000 thread creations an ID can
// fall in the handle range; when the two name different threads the owner is not known, and the caller does not spin
static thr_t *lock_owner(uint32_t tag) {
    thr_t *by_id = NULL;
    for (thr_t *x = g_all; x; x = x->all) if (!x->exited && (uint32_t)x->id == tag) { by_id = x; break; }
    thr_t *by_h = h_peek(tag, O_THREAD);
    if (by_h && by_h->exited) by_h = NULL;
    return by_id && by_h && by_id != by_h ? NULL : by_id ? by_id : by_h;
}
// Holding G. Whether o still owns the lock of this tag and is on a core. Not thr_runnable: a thread in host work (NVN) still runs, and FC 27's Job threads hold the lock there
static int lock_owner_runs(thr_t *o, uint32_t tag) {
    return lock_owner(tag) == o && !o->wkind && !o->sleeping && !o->native_wait && !(o->pause_req && !o->world);
}
#define LOCK_SPIN_CHECK_NS 4000   // how often the spin looks at the owner under G: G is the lock the owner's own unlock (svc 0x1B) needs
static inline uint32_t ld32_acq(uint64_t a) { return __atomic_load_n((uint32_t *)a, __ATOMIC_ACQUIRE); }
static int lock_spin(thr_t *t, uint32_t tag, uint64_t addr, uint64_t spin) {
    uint32_t want = tag | WAITERS_BIT;
    if (t->spin_skip == addr) {   // the last spin on this lock ended early and the SDK's retry found it held again: this time wait in the queue (FIFO, priority lending)
        t->spin_skip = 0;
        if (now_ns() - t->spin_skip_ns < peanuts_lock_spin_skip_ns()) return 0;
    }
    if (!spin || ld32(addr) != want) return 0;
    pthread_mutex_lock(&G);
    thr_t *o = lock_owner(tag);
    int runs = o && o != t && lock_owner_runs(o, tag);
    pthread_mutex_unlock(&G);
    if (!runs) return 0;
    atomic_fetch_add(&g_ls[LS_SPINS], 1);
    // The owner's fields are read only under G (it may unlock, exit and be freed meanwhile); between those checks only the lock word, which is guest memory
    uint64_t t0 = now_ns(), tc = t0, tn = t0; int end = LS_TIMEOUTS;
    for (uint32_t i = 1; ; i++) {
        if (ld32_acq(addr) != want) { end = LS_HITS; break; }
        if (i % 32 == 0) {
            tn = now_ns();
            if (tn - t0 >= spin) break;
            if (tn - tc >= LOCK_SPIN_CHECK_NS) {
                tc = tn;
                pthread_mutex_lock(&G); runs = lock_owner_runs(o, tag); pthread_mutex_unlock(&G);   // o is only compared until lock_owner finds it alive
                if (!runs && ld32(addr) == want) { end = LS_STOPPED; break; }   // the owner blocked, exited, or its tag now names another thread: wait as before
            }
        }
        cpu_relax();
    }
    tn = now_ns();
    atomic_fetch_add(&g_ls[end], 1); atomic_fetch_add(&g_ls[LS_NS], tn - t0);
    if (end != LS_HITS) return 0;
    t->spin_skip = addr; t->spin_skip_ns = tn;
    return 1;
}


// ---------- Threads ----------
extern void dm_thread_enter(uint64_t entry, uint64_t arg, uint64_t sp);   // entry.S
uint32_t (*dm_thread_tick_fn)(void);   // Gets the current game tick; registered when diag.c initializes (unit tests do not register it, the tick number is recorded as 0)
void crash_thread_init(void);
void guest_thread_init(void);   // thread.c: the single place that sets the per-thread TSD slots (x18, TLS, TLR)
void guest_thread_set_id(uint64_t id);   // thread.c: the thread's ID in its TLR
void guest_gate_stack(int own_stack);   // thread.c: the thread's gate slot and the stack its SVCs run on
// Switch priority → QoS class (DM_QOS_MAP=1; off by default until a phone A/B shows it saves power without dropping frames). Otherwise every guest thread runs at user-interactive
// whatever its priority, and the performance controller keeps all of them on fast cores at high clocks. Bands: priority <= e1 (the main thread is 44) user-interactive, <= e2 user-initiated,
// above that utility; DM_QOS_EDGES=e1,e2 moves them (default 44,59). Read once in svc_thread_main_init, before any other guest thread exists
static int g_qos_map, g_qos_e1 = 44, g_qos_e2 = 59;
static void qos_map_init(void) {
    const char *e = getenv("DM_QOS_MAP"), *d = getenv("DM_QOS_EDGES"); g_qos_map = e && atoi(e);
    if (d) sscanf(d, "%d,%d", &g_qos_e1, &g_qos_e2);
    if (g_qos_map) LOG("DM_QOS_MAP=1: guest threads get QoS by priority (≤%d interactive, ≤%d user-initiated, the rest utility)", g_qos_e1, g_qos_e2);
}
static plat_qos_t prio_qos(int prio) {
    if (!g_qos_map) return PLAT_QOS_USER_INTERACTIVE;
    return prio <= g_qos_e1 ? PLAT_QOS_USER_INTERACTIVE : prio <= g_qos_e2 ? PLAT_QOS_USER_INITIATED : PLAT_QOS_UTILITY;
}
static void qos_apply(thr_t *t) {   // on the thread itself, holding G (prio and qos are shared with scheduler readers)
    plat_qos_t q = prio_qos(t->prio);
    if ((uint32_t)q != t->qos && !plat_qos_set_self(q)) t->qos = (uint32_t)q;
}
// A host helper thread (audio notify / silent sink, vsync, movie decode) created from a guest thread inherits that thread's class; under DM_QOS_MAP it sets its own instead
void dm_host_helper_qos(plat_qos_t q) { if (g_qos_map) plat_qos_set_self(q); }
static const char *thr_name(thr_t *t, char *buf, size_t n);
// core lock (#641): the core lock, its preemption signal installed on first use
static pthread_once_t g_preempt_once = PTHREAD_ONCE_INIT;
static void preempt_install(void);
static void core_lock_take(thr_t *t) {
    if (!core_lock_on() || t->clk >= 0 || t->host_owned) return;   // (a host-owned guest thread waits in host code: never)
    if (g_core_lock_end && now_ns() > g_core_lock_end) return;   // past the boot window: the threads run free
    uint64_t m = t->mask; if (!m || (m & (m - 1))) return;   // several cores: runs free
    int c = __builtin_ctzll(m); if (c > 3) return;
    pthread_once(&g_preempt_once, preempt_install);
    pthread_mutex_lock(&g_core_lk[c].m); uint64_t my = g_core_lk[c].next++;
    // Limits: a holder that blocks in host code without dm_thread_native_wait keeps this core's waiters waiting until it reaches an SVC (no known path does; documented
    // limit). And after a native wait the thread runs without the lock until its next SVC exit, so the lock is weaker than Horizon's in that window
    while (g_core_lk[c].serving != my) {
        thr_t *o = g_core_lk[c].owner;
        // a higher priority preempts the holder at once; the core's threads otherwise stay exclusive (a time slice for any waiter gave Xenoblade 7 hitches in 5 min instead of 3)
        if (o && o != t && t->prio < o->prio) { atomic_store(&o->preempt_req, 1); pthread_kill(o->pt, SIGURG); }
        struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); ts.tv_nsec += 1000000; if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
        pthread_cond_timedwait(&g_core_lk[c].c, &g_core_lk[c].m, &ts);   // (1 ms: the holder may have been in host code at the signal)
    }
    g_core_lk[c].owner = t;
    pthread_mutex_unlock(&g_core_lk[c].m); t->clk = c;
}
static void core_lock_give(thr_t *t) {
    if (t->clk < 0) return;
    int c = t->clk; t->clk = -1;
    pthread_mutex_lock(&g_core_lk[c].m); g_core_lk[c].owner = NULL; g_core_lk[c].serving++; pthread_cond_broadcast(&g_core_lk[c].c); pthread_mutex_unlock(&g_core_lk[c].m);
}
static void thr_free(thr_t *t);
static void *thread_main(void *p) {
    thr_t *t = p;
    pthread_setspecific(g_keythr, t);
    // CreateThread may already have linked t into g_all: readers and SetThreadPriority hold G.
    pthread_mutex_lock(&G);
    plat_qos_set_self(prio_qos(t->prio));
    t->qos = (uint32_t)plat_qos_of(pthread_self());
    t->mport = plat_thread_of(pthread_self()); t->host_work = &dm_host_work;
    pthread_mutex_unlock(&G);
    crash_thread_init();
    guest_thread_init(); guest_thread_set_id(t->id);
    t->clk = -1;   // core lock, no core lock held yet
    guest_gate_stack(1);   // the guest runs on its own stack from dm_thread_enter on: this pthread's stack below this frame is where its SVCs run
    pthread_mutex_lock(&G); while (!t->started && !t->exited) pthread_cond_wait(&t->cv, &G);
    if (!t->started) { pthread_setspecific(g_keythr, NULL); thr_free(t); pthread_mutex_unlock(&G); return NULL; }   // closed before StartThread (CloseHandle)
    t->entered = 1; pthread_mutex_unlock(&G);
    { char nb[48], hn[64]; snprintf(hn, sizeof hn, "%#x %s", t->handle, thr_name(t, nb, sizeof nb)); plat_thread_set_name(hn); }   // the guest's name (set before StartThread) for sample / Instruments
    core_lock_take(t);   // core lock
    dm_thread_enter(t->entry, t->arg, t->stack_top);   // Does not return: the guest must exit through ExitThread
    die("guest thread entry returned");
}
static void thr_free(thr_t *t) {   // Holding G; unlink from the all-threads chain and free
    for (thr_t **p = &g_all; *p; p = &(*p)->all) if (*p == t) { *p = t->all; break; }
    for (thr_t *u = g_all; u; u = u->all)   // no handoff entry may point at the freed object (note_runnable reads the waker's epoch)
    {
        for (int i = 0; i < u->nhand; ) if (u->hand[i].by == t) u->hand[i] = u->hand[--u->nhand]; else i++;
        if (u->start_by == t) u->start_by = NULL;
        if (atomic_load(&u->wake_by) == t) atomic_store(&u->wake_by, NULL);   // #299
    }
    pthread_cond_destroy(&t->cv); pthread_cond_destroy(&t->pcv); free(t);
}
static void wake_sync_waiters(const void *obj);
static void thread_exit(thr_t *t) {
    t->exit_ns = now_ns(); t->exit_tick = dm_thread_tick_fn ? dm_thread_tick_fn() : 0;
    // No logging here: the exit happens on the guest thread's own stack (some are only a dozen or so KiB), and a printf with floating point would blow the stack (real-device smoke test: SIGBUS when LibcurlResolver exits, backtrace fprintf → __dtoa). Only the time is recorded, and it is printed later in the state dump
    pthread_mutex_lock(&G);
    // a paused thread does not exit until it is resumed, as on Horizon (the resume of an exited thread is InvalidState, which nn::os aborts on); as thr_svc_leave
    while (atomic_load(&t->pause_req)) { t->paused = 1; pthread_cond_broadcast(&t->pcv); pthread_cond_wait(&t->pcv, &G); }
    t->exited = 1;
    main_handoff_notify(t);
    wake_sync_waiters(t);   // Synchronization waiters on this thread re-check
    atomic_store(&t->svc_regs, NULL);   // the gate frame is on this pthread's stack, which goes away
    pthread_setspecific(g_keythr, NULL);
    if (t->closed && !t->pins) thr_free(t);
    pthread_mutex_unlock(&G);
    pthread_exit(NULL);
}
void dm_thread_returned(void) { die("guest thread entry function returned (Horizon requires ExitThread)"); }

// IL2CPP's Boehm garbage collector stops the world: SetThreadActivity(handle, paused) on each thread, GetThreadContext3 to read registers for roots, scan the stack, then resume. Both used to be placeholders that reported success:
// threads kept running and the context was empty, so the collector missed pointers held only in registers and freed objects still in use (finalizers releasing native resources with them). They now really stop, as on Horizon:
//   · inside an SVC (the gate frame holds every register): stopped at once, context = the gate frame; if still paused when the SVC returns, the thread waits at the exit for the resume;
//   · running guest code: send SIGUSR2; the handler saves the ucontext and waits there for the resume (guest code holds no host locks, so the handler may take G);
//   · inside host code (HLE functions etc.): the handler does not stop it; the requester resends every 100 µs until the thread is back in guest code or enters an SVC.
module_t *module_of(const void *p);
// guest code outside the modules. A companion package's helper (engine/peanuts/rt/peanuts_helper.cpp) is code of the package that a patched call of the game runs on
// the game's own thread, in pages beside main that belong to no module. Without this the pause signal took a thread in it for one in host code and never stopped it there: a
// stop requested while the helper waited (for one of the game's locks, say) could not complete. The helper holds no host lock, so it stops as game code does.
// One range, set once before any thread can be in it and never changed: read without a lock, also from the signal handler
static _Atomic uint64_t g_xcode_lo, g_xcode_hi;
void dm_guest_code_range(uint64_t lo, uint64_t hi) { atomic_store(&g_xcode_hi, hi); atomic_store(&g_xcode_lo, lo); }
static int guest_code_extra(uint64_t pc) { uint64_t lo = atomic_load(&g_xcode_lo); return lo && pc >= lo && pc < atomic_load(&g_xcode_hi); }

static void on_pause_sig(int sig, siginfo_t *si, void *uc_) {
    (void)sig; (void)si;
    thr_t *t = pthread_getspecific(g_keythr);
    if (!t || !atomic_load(&t->pause_req) || atomic_load(&t->svc_regs)) return;
    ucontext_t *uc = uc_;
    if (!module_of((void *)PLAT_UC_PC(uc)) && !guest_code_extra(PLAT_UC_PC(uc))) return;   // in host code: do not stop; the requester resends   // a companion's helper code is guest code too (guest_code_extra)
    pthread_mutex_lock(&G);
    if (t->pause_req) {
        for (int i = 0; i < 29; i++) t->ctx_x[i] = PLAT_UC_X(uc, i);
        // x18 is the Apple platform register: the rewriter keeps the guest's x18 in its thread slot (patch_nso.py K18), and compiled game code may hold an object pointer there,
        // which a collector scanning this context (IL2CPP's, through GetThreadContext3) would otherwise not see. The rewriter's x18 sequences also park two registers up to 24 bytes
        // below sp for a few instructions, so the reported sp is 32 bytes lower: the collector scans the stack upward from it, and a few extra words cost a conservative scan nothing
        t->ctx_x[18] = (uint64_t)(uintptr_t)dm_slot_get(18);
        t->ctx_fp = PLAT_UC_FP(uc); t->ctx_lr = PLAT_UC_LR(uc);
        t->ctx_sp = PLAT_UC_SP(uc) - 32; t->ctx_pc = PLAT_UC_PC(uc); t->ctx_pstate = (uint32_t)PLAT_UC_CPSR(uc);
        memcpy(t->ctx_v, PLAT_UC_V(uc), sizeof t->ctx_v); t->ctx_fpcr = PLAT_UC_FPCR(uc); t->ctx_fpsr = PLAT_UC_FPSR(uc);
        t->ctx_ok = 1; t->paused = 1; pthread_cond_broadcast(&t->pcv);
        while (t->pause_req) pthread_cond_wait(&t->pcv, &G);
        t->paused = 0; t->ctx_ok = 0;
    }
    pthread_mutex_unlock(&G);
}
// core lock preemption (core_lock_take): in guest code, the holder gives its core up and queues again behind the higher-priority waiter
static void on_preempt_sig(int sig, siginfo_t *si, void *uc_) {
    (void)sig; (void)si;
    thr_t *t = pthread_getspecific(g_keythr);
    if (!t || !atomic_exchange(&t->preempt_req, 0) || t->clk < 0 || atomic_load(&t->svc_regs)) return;
    ucontext_t *uc = uc_;
    if (!module_of((void *)PLAT_UC_PC(uc)) && !guest_code_extra(PLAT_UC_PC(uc))) return;   // in host code: not stopped there (the waiter signals again)
    int e = errno; core_lock_give(t); core_lock_take(t); errno = e;
}
static void preempt_install(void) {
    struct sigaction sa = {.sa_sigaction = on_preempt_sig, .sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESTART};
    sigemptyset(&sa.sa_mask); sigaction(SIGURG, &sa, NULL);
}
// called by the gate on SVC entry / exit (gate_dispatch in hle.c)
void thr_svc_enter(uint64_t *regs, uint64_t pc) {
    thr_t *t = pthread_getspecific(g_keythr); if (!t) return;
    if (dm_core_excl_held && dm_core_excl_release) dm_core_excl_release();   // an SVC is where a thread blocks (dm_core_excl_held above)
    core_lock_give(t);   // core lock
    t->svc_pc = pc; t->svc_x18 = (uint64_t)(uintptr_t)dm_slot_get(18); atomic_store(&t->svc_regs, regs); atomic_fetch_or(&t->svc_state, 1);
    if (atomic_load_explicit(&t->qos_pending, memory_order_relaxed) && atomic_exchange(&t->qos_pending, 0)) {
        pthread_mutex_lock(&G); qos_apply(t); pthread_mutex_unlock(&G);
    }
    if (atomic_load(&t->pause_req)) { pthread_mutex_lock(&G); if (t->pause_req && !t->paused) { t->paused = 1; pthread_cond_broadcast(&t->pcv); } pthread_mutex_unlock(&G); }
}
void thr_svc_leave(void) {
    thr_t *t = pthread_getspecific(g_keythr); if (!t) return;
    core_lock_take(t);   // core lock
    // stamp wake return time and advance svc_gen once thr_svc_leave finishes (#299)
    int in = 1; if (atomic_compare_exchange_strong(&t->svc_state, &in, 0)) {   // no pause requested: G is not needed (every other thread's SVC takes it)
        if (t->wake_ts_pending) { t->wake_ts_pending = 0; atomic_store(&t->hand_epoch_ns, now_ns()); }
        atomic_fetch_add(&t->svc_gen, 1); atomic_store(&t->svc_regs, NULL); return;
    }
    pthread_mutex_lock(&G);
    while (t->pause_req) { t->paused = 1; pthread_cond_broadcast(&t->pcv); pthread_cond_wait(&t->pcv, &G); }
    t->paused = 0; atomic_fetch_and(&t->svc_state, ~1);
    if (t->wake_ts_pending) { t->wake_ts_pending = 0; atomic_store(&t->hand_epoch_ns, now_ns()); }
    atomic_fetch_add(&t->svc_gen, 1); atomic_store(&t->svc_regs, NULL);
    pthread_mutex_unlock(&G);

}
static void pause_install(void) {
    struct sigaction sa = {.sa_sigaction = on_pause_sig, .sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESTART};
    sigemptyset(&sa.sa_mask);
    sigaction(SIGUSR2, &sa, NULL);
}
// every game thread stopped, for the companion runtime's writes "with the guest stopped" (engine/peanuts: a package's write batch checks values and stores several
// words; Eden suspends the emulated threads around it). Built on the pause above (SetThreadActivity), so a stopped thread is where that leaves it:
//   - in game code (or a companion helper's), between two instructions, held in the pause signal's handler: it holds no host lock;
//   - inside an SVC: it may still finish the SVC's host work, but cannot return to game code (thr_svc_leave needs G, which the caller of dm_guest_stop_all holds);
//   - in a native HLE wait (native_wait): it cannot come back from it for the same reason (dm_thread_native_wait takes G).
// A thread in other host code (an HLE call) is not stopped there: the signal is sent again every 100 us until it is back in game code or enters an SVC, as for SetThreadActivity.
// That is what Eden gives under NCE (a signal stops a thread between two instructions, anywhere), with one thing less: Eden waits for a thread's SVC to end, here an SVC
// that copies into the game's memory without G (a file read into a game buffer, hle_fs.c; the memory SVCs' answers, hle_svc.c) may still do so during the stop.
// Not stopped: the calling thread, threads the host made for itself (host_owned: the audio renderer's, the movie player's), and every host thread (audio output, GPU workers).
// A thread the game itself pauses (IL2CPP's collector, SetThreadActivity) is the game's: this waits for that pause to be complete like for its own, and does not resume it.
// Threads are looked at again on every pass, G being given up between passes: a thread started meanwhile is asked to stop too, one that exits is gone.
// 0: all are stopped and G IS HELD until dm_guest_resume_all (so the caller must not call anything that takes G: no thread SVC, no thread list or dump);
// -1: not all stopped within timeout_ns; -2: another stop was under way for all of timeout_ns. After -1 and -2 every thread runs again and nothing is held.
// One stop at a time (g_world_mu): a second caller waits for the first, within its own bound
static pthread_mutex_t g_world_mu = PTHREAD_MUTEX_INITIALIZER;
static void world_release(void) {   // holding G: the threads this stop paused run again
    for (thr_t *t = g_all; t; t = t->all) if (t->world) {
        // (paused of a thread held in the signal handler is the handler's to clear when it leaves: until then it is still there, and a new stop finds it so)
        t->world = 0; if (!t->ctx_ok) t->paused = 0; atomic_store(&t->pause_req, 0); atomic_fetch_and(&t->svc_state, ~2); pthread_cond_broadcast(&t->pcv);
    }
}
int dm_guest_stop_all(uint64_t timeout_ns) {
    thr_t *me = pthread_getspecific(g_keythr);
    uint64_t t0 = now_ns();
    while (pthread_mutex_trylock(&g_world_mu)) {
        if (now_ns() - t0 >= timeout_ns) return -2;
        struct timespec ts = {0, 100000}; nanosleep(&ts, 0);
    }
    pthread_mutex_lock(&G);
    for (;;) {
        int pending = 0;
        for (thr_t *t = g_all; t; t = t->all) {
            if (t == me || !t->started || t->exited || t->host_owned) continue;
            if (!t->world && !atomic_load(&t->pause_req)) {   // not asked yet (also: started since the last pass)
                t->world = 1; atomic_store(&t->pause_req, 1);
                // Inside an SVC: stopped as far as game code goes. Still in the signal handler of the stop before this one (resumed, not yet woken): it sees the new
                // request and stays. Else not stopped yet, whatever an earlier pause left in the flag
                t->paused = (atomic_fetch_or(&t->svc_state, 2) & 1) != 0 || t->ctx_ok || (t->native_wait > 0 && t->nat_ctx_ok);   // a native wait with an exact context counts as stopped too
            }
            // Ours or the game's own pause under way (pause_req without world): either way not stopped until it says so
            // Any native wait is skipped, exact or not: this stop needs no register context and holds G, so the thread cannot leave the wait for game code meanwhile
            if (!t->paused && !t->native_wait) { pending++; pthread_kill(t->pt, SIGUSR2); }   // holding G: a thread not yet exited under G is still there to signal
        }
        if (!pending) return 0;   // G and g_world_mu stay held
        if (now_ns() - t0 >= timeout_ns) break;
        pthread_mutex_unlock(&G);   // the handlers and the SVC gates need G to report
        { struct timespec ts = {0, 100000}; nanosleep(&ts, 0); }
        pthread_mutex_lock(&G);
    }
    world_release();
    pthread_mutex_unlock(&G); pthread_mutex_unlock(&g_world_mu);
    return -1;
}
void dm_guest_resume_all(void) { world_release(); pthread_mutex_unlock(&G); pthread_mutex_unlock(&g_world_mu); }
// Between dm_guest_stop_all and dm_guest_resume_all: how many game threads may be executing in [lo, hi) of code or come back into it, for a writer of several
// instructions there. Conservative: a thread counts when its pc, its link register, any of its general registers or any 8-byte word of its stack from the saved sp to the
// stack's top lies in the range (a return address of a caller's frame, a saved register). A wrong hit costs the writer a retry; a miss would let a thread run half of an
// old sequence and half of a new one. Registers and sp: the pause signal's saved context, the SVC gate's frame, or for a thread in a native wait the stack address it
// recorded on entry (nat_sp, less 1 KiB for the frames of the wait itself; its registers were saved by the host frames above that or are not known: the stack is what is
// looked at). A thread of which none of these is known counts as inside. Threads the host made for itself run on and are not looked at
static int in_range(uint64_t v, uint64_t lo, uint64_t hi) { return v >= lo && v < hi; }
static int stack_in_range(uint64_t sp, uint64_t top, uint64_t lo, uint64_t hi) {
    // Read through the kernel, page by page, and ended by the first page that cannot be read: the thread may stand on a stack that is not the one it was created with
    // (a game's fibers), so nothing is assumed mapped between sp and a top. To the thread's own top when sp lies under it within 8 MB, else 1 MB up from sp
    sp &= ~7ull;
    uint64_t end = top > sp && top - sp <= (8ull << 20) ? top : sp + (1ull << 20), buf[512];
    for (uint64_t p = sp; p < end; ) {
        size_t n = 4096 - (size_t)(p & 4095); if (n > end - p) n = (size_t)(end - p);
        if (plat_mem_read(p, buf, n)) break;
        for (size_t i = 0; i + 8 <= n; i += 8) if (in_range(buf[i / 8], lo, hi)) return 1;
        p += n;
    }
    return 0;
}
int dm_guest_stopped_in(uint64_t lo, uint64_t hi) {
    thr_t *me = pthread_getspecific(g_keythr); int n = 0;
    for (thr_t *t = g_all; t; t = t->all) {
        if (t == me || !t->started || t->exited || t->host_owned) continue;
        const uint64_t *r = atomic_load(&t->svc_regs); int hit = 0; uint64_t sp = 0;
        if (r) { hit = in_range(t->svc_pc, lo, hi); for (int i = 0; i < 31 && !hit; i++) hit = in_range(r[i], lo, hi); sp = r[99]; }
        else if (t->ctx_ok) { hit = in_range(t->ctx_pc, lo, hi) || in_range(t->ctx_lr, lo, hi) || in_range(t->ctx_fp, lo, hi); for (int i = 0; i < 29 && !hit; i++) hit = in_range(t->ctx_x[i], lo, hi); sp = t->ctx_sp; }
        else if (t->native_wait && t->nat_sp) { if (t->nat_ctx_ok && (in_range(t->nat_pc, lo, hi) || in_range(t->nat_lr, lo, hi) || in_range(t->nat_fp, lo, hi))) hit = 1; sp = t->nat_sp - 1024; }
        else hit = 1;
        if (!hit && sp) hit = stack_in_range(sp, t->stack_top, lo, hi);
        n += hit;
    }
    return n;
}

// Horizon svc::ThreadContext (arm64, 0x320 bytes)
typedef struct { uint64_t r[29], fp, lr, sp, pc; uint32_t pstate, pad; __uint128_t v[32]; uint32_t fpcr, fpsr; uint64_t tpidr; } hz_ctx_t;
_Static_assert(sizeof(hz_ctx_t) == 0x320, "ThreadContext");
static void ctx_fill(const thr_t *t, hz_ctx_t *o) {   // holding G, t is stopped
    memset(o, 0, sizeof *o);
    const uint64_t *r = atomic_load(&t->svc_regs);
    if (r) {   // gate frame: x0..x30 at +0, q0..q31 at +256, nzcv / fpsr / fpcr at +768 / +776 / +784, the gate block's sp at +792 (the guest's sp before the gate block's push less 16)
        for (int i = 0; i < 29; i++) o->r[i] = r[i];
        o->r[18] = t->svc_x18;   // the gate frame's x18 is the host's (see on_pause_sig)
        o->fp = r[29]; o->lr = r[30]; o->sp = r[99]; o->pc = t->svc_pc; o->pstate = (uint32_t)r[96];
        memcpy(o->v, r + 32, sizeof o->v); o->fpsr = (uint32_t)r[97]; o->fpcr = (uint32_t)r[98];
    } else if (t->ctx_ok) {
        memcpy(o->r, t->ctx_x, sizeof o->r); o->fp = t->ctx_fp; o->lr = t->ctx_lr; o->sp = t->ctx_sp; o->pc = t->ctx_pc; o->pstate = t->ctx_pstate;
        memcpy(o->v, t->ctx_v, sizeof o->v); o->fpcr = t->ctx_fpcr; o->fpsr = t->ctx_fpsr;
    } else if (t->native_wait && t->nat_ctx_ok) {   // stopped in a native HLE wait entered on the big stack (exact context)
        o->r[18] = t->nat_x18;
        for (int i = 0; i < 10; i++) o->r[19 + i] = t->nat_x19_28[i];
        o->fp = t->nat_fp; o->lr = t->nat_lr; o->sp = t->nat_sp; o->pc = t->nat_pc;
    }
}

// DM_HITCH_DUMP=<ms>[:<s>] (diagnostic): when no frame has been presented for <ms>, from <s> seconds after the start on, log every guest thread once per stall: priority, core and
// mask, what it waits on, its last SVC and call site, and where it is (pc, lr and the frame-pointer chain: up to 8 guest frames, the host frames above them; x0-x2 and x19-x25
// when it runs guest code), read with the thread suspended for a moment. At most 24 stalls per run. It found Breath of the Wild's job queue poll (patch_nso.py "Spin waits")
_Atomic uint64_t dm_present_ns;   // nvn_mtl.m present_enqueue (every graphics API): when the last present was made (host monotonic ns)
typedef struct {   // what one dump line needs, copied under G so that a thread that exits meanwhile is not read
    uint32_t handle, svc; int prio, core, rs, sleeping, host_work, wkind;
    uint64_t mask, waddr, wkey, lr;
    char name[48];
    int have, npc, guest;   // have: the registers were read; guest: pc is in a guest module
    uint64_t x[10], pc[24];   // x0-x2, x19-x25; the pc, the lr and the frame-pointer chain
} hitch_t;
// Holding G (thr_free and the exit flag need it, so no thread in the list is freed or leaves meanwhile). Between the suspend and the resume only mach calls and memory reads
// run: no malloc, no stdio, no dladdr (the suspended thread may hold their locks). The symbols are looked up after every thread runs again
static void hitch_grab(thr_t *t, hitch_t *h) {
    memset(h, 0, sizeof *h);
    h->handle = t->handle; h->svc = t->last_svc; h->prio = t->prio; h->core = t->core; h->mask = t->mask; h->wkind = t->wkind & 7; h->waddr = t->waddr; h->wkey = t->wkey;
    h->lr = t->last_lr; h->sleeping = t->sleeping; h->host_work = t->host_work && *t->host_work; h->rs = -1;
    char nb[48]; snprintf(h->name, sizeof h->name, "%s", thr_name(t, nb, sizeof nb));
    if (!t->mport) return;
    h->rs = plat_thread_run_state(t->mport);
    if (plat_thread_suspend(t->mport)) return;
    plat_regs_t st;
    if (!plat_thread_get_regs(t->mport, &st)) {
        uint64_t pc = st.pc, fp = st.fp;
        h->have = 1; h->guest = module_of((void *)pc) != NULL;
        h->x[0] = st.x[0]; h->x[1] = st.x[1]; h->x[2] = st.x[2]; for (int i = 19; i <= 25; i++) h->x[3 + i - 19] = st.x[i];
        h->pc[h->npc++] = pc; h->pc[h->npc++] = st.lr;
        while (h->npc < 24) {
            uint64_t fr[2]; if (!fp || plat_mem_read(fp, fr, 16)) break;
            h->pc[h->npc++] = fr[1]; fp = fr[0];
        }
    }
    plat_thread_resume(t->mport);
}
static void hitch_log(const hitch_t *h) {
    static const char *kinds[] = {"run", "mutex", "condvar", "address", "sync"};
    char w[900]; size_t q = 0, n = sizeof w; w[0] = 0;
    if (h->have) {
        if (h->guest) { q += (size_t)snprintf(w + q, n - q, " [x0=%#llx x1=%#llx x2=%#llx", (unsigned long long)h->x[0], (unsigned long long)h->x[1], (unsigned long long)h->x[2]);
            for (int i = 0; i < 7; i++) q += (size_t)snprintf(w + q, n - q, " x%d=%#llx", 19 + i, (unsigned long long)h->x[3 + i]);
            q += (size_t)snprintf(w + q, n - q, "]"); }
        for (int k = 0, g = 0; k < h->npc && g < 8 && q < n - 80; k++) {
            uint64_t a = h->pc[k]; module_t *m = module_of((void *)a); Dl_info di;
            if (m) { q += (size_t)snprintf(w + q, n - q, " %s+%#llx", m->name, (unsigned long long)(a - (uint64_t)m->base)); g++; }
            else if (k > 5) continue;
            else if (dladdr((void *)a, &di) && di.dli_sname) q += (size_t)snprintf(w + q, n - q, " %s", di.dli_sname);
            else q += (size_t)snprintf(w + q, n - q, " %#llx", (unsigned long long)a);
        }
    }
    module_t *m = module_of((void *)h->lr);
    LOG("  %#x '%s' prio %d core %d mask %#llx %s %#llx/%#llx%s%s state %d svc %#x lr=%s+%#llx at:%s", h->handle, h->name, h->prio, h->core, (unsigned long long)h->mask,
        kinds[h->wkind], (unsigned long long)h->waddr, (unsigned long long)h->wkey, h->sleeping ? " sleeping" : "", h->host_work ? " host-work" : "", h->rs, h->svc, m ? m->name : "?",
        (unsigned long long)(m ? h->lr - (uint64_t)m->base : h->lr), w);
}
static void *hitch_main(void *arg) {
    plat_thread_set_name("dm hitch dump");
    const char *e = arg; uint64_t lim = (uint64_t)atoi(e) * 1000000ull, seen = 0, skip = 0; int n = 0;
    if (strchr(e, ':')) skip = (uint64_t)atoi(strchr(e, ':') + 1) * 1000000000ull;
    extern uint64_t g_t0_ns;
    static hitch_t hs[256];
    while (n < 24) {
        { struct timespec ts = {0, 2000000}; nanosleep(&ts, 0); }
        uint64_t p = atomic_load(&dm_present_ns), now = now_ns();
        if (!p || p == seen || now - p < lim || now - g_t0_ns < skip) continue;
        seen = p; n++;
        LOG("hitch dump %d: no present for %.1f ms", n, (now - p) / 1e6);
        int nt = 0;
        pthread_mutex_lock(&G); for (thr_t *t = g_all; t && nt < 256; t = t->all) if (t->started && !t->exited) hitch_grab(t, &hs[nt++]); pthread_mutex_unlock(&G);
        for (int k = 0; k < nt; k++) hitch_log(&hs[k]);
    }
    return NULL;
}
static void hitch_init(void) {
    const char *e = getenv("DM_HITCH_DUMP"); if (!e || atoi(e) <= 0) return;
    pthread_t th; pthread_create(&th, NULL, hitch_main, (void *)e); pthread_detach(th);
    LOG("DM_HITCH_DUMP=%s: the guest threads are logged when no frame is presented for that many ms", e);
}
// Register the main thread and return its handle (passed to nnosInitialize as the main thread handle)
uint32_t svc_thread_main_init(void) {
    pthread_key_create(&g_keythr, NULL);
    qos_map_init();
    { int v = core_preempt_env(); g_core_preempt = v >= 0 ? v == 1 : DM_GAME_CORE_PREEMPT == 1; }   // 2 and 3 (core_preempt lock, lock_run) are the core lock, not core_preempt
    { const char *e = getenv("DM_MAIN_HANDOFF_NOTIFY"); g_main_handoff_notify = e ? atoi(e) != 0 : 1; }   // default on Android (avoids 50 us nanosleep timer-slack stalls in dm_yield_to_core_peers)
    if (g_main_handoff_notify) {
        wait_cv_init(&g_main_handoff_cv);
        LOG("guest threads: notified same-core handoffs (DM_MAIN_HANDOFF_NOTIFY=1)");
    }
    pause_install();
    hitch_init();
    thr_t *t = calloc(1, sizeof *t);
    wait_cv_init(&t->cv); pthread_cond_init(&t->pcv, NULL);   // wait_cv_init (WAIT_CLOCK)
    // Its affinity is its ideal core alone, as Horizon creates every thread (Mesosphere KThread::Initialize); it was 7, which a same-core handoff now takes for a thread that can run elsewhere (dm_yield_to_core_peers)
    t->started = t->entered = 1; t->prio = 44; t->core = 0; t->mask = 1; t->pt = pthread_self(); t->mport = plat_thread_of(t->pt); t->host_work = &dm_host_work;
    // The iOS boot pthread inherits default QoS. Apply the guest policy before
    // publishing the main thread, just as workers do before running guest code.
    qos_apply(t);
    t->qos = (uint32_t)plat_qos_of(pthread_self());
    pthread_mutex_lock(&G); t->handle = h_new(O_THREAD, t); t->id = g_next_id++; t->all = g_all; g_all = t; pthread_mutex_unlock(&G);
    pthread_setspecific(g_keythr, t);
    t->clk = -1; core_lock_take(t);   // core lock
    if (core_lock_on()) {
        // the profile's core_preempt lock_run holds it for the whole run (Super Mario Galaxy: a race in any scene load, minutes in), lock for the first 20 s; DM_CORE_LOCK_SECS overrides either
        const char *w = getenv("DM_CORE_LOCK_SECS"); long secs = w ? atol(w) : core_preempt_env() < 0 && DM_GAME_CORE_PREEMPT == 3 ? 0 : 20;
        g_core_lock_end = secs > 0 ? now_ns() + (uint64_t)secs * 1000000000ull : 0;
        LOG("DM_CORE_PREEMPT=lock: the guest threads of one core take turns, as on Horizon (a core's lock held in guest code, given up at SVCs; preempted by a higher priority), %s",
            g_core_lock_end ? "for the first seconds (DM_CORE_LOCK_SECS)" : "for the whole run"); }
    guest_thread_set_id(t->id);   // main.c ran guest_thread_init before this, and no guest code has run yet
    plat_thread_set_name("0x1001 main thread");
    LOG("main guest thread QoS %#x (priority %d)", t->qos, t->prio);
    return t->handle;
}

uint32_t dm_guest_work_qos(unsigned *count) {
    uint32_t qos = PLAT_QOS_UNSPECIFIED; unsigned n = 0;
    pthread_mutex_lock(&G);
    for (thr_t *t = g_all; t; t = t->all) {
        if (t->handle == 0x1001) continue;
        if (!n) qos = t->qos; else if (qos != t->qos) qos = UINT32_MAX;
        n++;
    }
    pthread_mutex_unlock(&G);
    if (count) *count = n;
    return qos;
}

// ---------- Synchronization objects ----------
static int sig_obj(uint32_t h, int *bad) {    // 1 = signaled (holding G)
    unsigned i = h - 0x1000;
    if (h == H_CUR_THREAD) return 0;
    if (i == 0 || i >= MAX_H) { *bad = 1; return 0; }
    switch (g_h[i].type) {
    case O_THREAD: return ((thr_t *)g_h[i].obj)->exited;
    case O_EVENT_R: return ((event_t *)g_h[i].obj)->signaled;
    default: *bad = 1; return 0;
    }
}
// Complete the wait under G. A thread handle can close or an event can clear
// before the woken pthread runs, so it must not look up the handle again.
static void wake_sync_waiters(const void *obj) {
    for (thr_t *w = g_wait; w; ) { thr_t *n = w->next;
        if (w->wkind == 4) for (int i = 0; i < w->whn; i++) {
            unsigned k = w->whs[i] - 0x1000;
            if (k > 0 && k < MAX_H && g_h[k].obj == obj) { wake(w, i); break; }
        }
        w = n; }
}

static int64_t now_mono_ns(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1000000000ll + ts.tv_nsec; }
void dm_guest_clock_advanced(void) {
    if (!dm_detclock_enabled()) return;
    pthread_mutex_lock(&G);
    for (thr_t *t = g_wait; t; t = t->next) if (t->wkind) pthread_cond_signal(&t->cv);
    pthread_mutex_unlock(&G);
}

// Handle thread / synchronization SVCs; returns 1 = handled
static const char *thr_name(thr_t *t, char *nb, size_t n) {   // SDK ThreadType+0x1a0 = name pointer
    if (!t->arg) return t->handle == 0x1001 ? "main thread" : "?";
    uint64_t np = 0;
    if (plat_mem_read(t->arg + 0x1a0, &np, 8) || !np || plat_mem_read(np, nb, n - 1)) return "?";
    nb[n - 1] = 0; return nb;
}
// for hle_fontll.c (dm_core_excl_held above). Whether the caller leaves such a resource to guest thread `owner` between two of its uses, as its core
//   would on Horizon: both pinned to the same core, and owner alive, runnable and of the same or a higher priority (a core runs no lower-priority thread beside it,
//   and one of the same priority only once it blocks). 0 for a host thread, an owner gone, or threads Horizon could put on different cores
int dm_thread_core_excl_wait(uint64_t owner) {
    thr_t *self = pthread_getspecific(g_keythr); if (!self || !owner) return 0;
    int r = 0;
    pthread_mutex_lock(&G);
    for (thr_t *t = g_all; t; t = t->all) if (t->id == owner) {
        r = t != self && t->started && !t->exited && thr_runnable(t) && t->mask == self->mask && !(self->mask & (self->mask - 1)) && t->prio <= self->prio;
        break;
    }
    pthread_mutex_unlock(&G);
    return r;
}
void dm_thread_describe(uint64_t id, char *buf, size_t n) {
    snprintf(buf, n, "a host thread");
    if (!id) return;
    pthread_mutex_lock(&G);
    for (thr_t *t = g_all; t; t = t->all) if (t->id == id) {
        char nb[32]; snprintf(buf, n, "'%s' (priority %d, core %d, mask %#llx)", thr_name(t, nb, sizeof nb), t->prio, t->core, (unsigned long long)t->mask); break; }
    pthread_mutex_unlock(&G);
}

// The calling thread's time in guest waits since its last call (nvn_present.c's [longframe] attribution): in all, the longest one, its kind and the name of the thread
// that ended it ("host" for a host thread's signal, "timeout" when none did); SleepThread's sleeps; native HLE waits (a service's blocking call). 0 = not a guest thread
static const char *const g_wkname[] = {"", "mutex", "condvar", "address", "sync"};
int dm_guest_wait_take(uint64_t *total_ns, uint64_t *max_ns, uint64_t *sleep_ns, uint64_t *native_ns, char *what, size_t n) {
    thr_t *t = pthread_getspecific(g_keythr); if (!t) return 0;
    pthread_mutex_lock(&G);
    *total_ns = t->gw_ns; *max_ns = t->gw_max_ns; *sleep_ns = t->gsl_ns; *native_ns = t->gnat_ns; t->gsl_ns = t->gnat_ns = 0;
    if (n && t->gw_max_ns < 20000000ull) what[0] = 0;   // (only a long wait is named: the presenting thread calls this every frame)
    else if (n) {
        thr_t *by = t->gw_max_by ? h_peek(t->gw_max_by, O_THREAD) : NULL; char nb[48]; int k = t->gw_max_kind >= 0 && t->gw_max_kind <= 4 ? t->gw_max_kind : 0;
        if (!t->gw_max_ns) what[0] = 0;
        else if (by) snprintf(what, n, "%s, ended by %#x '%s'", g_wkname[k], by->handle, thr_name(by, nb, sizeof nb));
        else snprintf(what, n, "%s, ended by %s", g_wkname[k], t->gw_max_by ? "an exited thread" : "a host thread or its timeout");
    }
    t->gw_ns = t->gw_max_ns = 0; t->gw_max_by = 0; t->gw_max_kind = 0;
    pthread_mutex_unlock(&G);
    return 1;
}
// Soak readings (DM_SOAK): handle table usage, live guest threads, total thread objects (including exited but not yet freed)
void thr_counts(int *handles, int *live, int *objs) {
    int nh = 0, nl = 0, no = 0;
    pthread_mutex_lock(&G);
    for (int i = 1; i < MAX_H; i++) nh += g_h[i].type != O_FREE;
    for (thr_t *t = g_all; t; t = t->all) { no++; nl += t->started && !t->exited; }
    pthread_mutex_unlock(&G);
    *handles = nh; *live = nl; *objs = no;
}
// The game's threads that hold a slot of the process's thread resource limit, as Horizon counts them: created (started or not) and not yet exited (GetInfo FreeThreadCount, hle_svc.c).
// Guest threads the host spawns for itself are not the game's
int thr_limit_used(void) {
    int n = 0;
    pthread_mutex_lock(&G);
    for (thr_t *t = g_all; t; t = t->all) n += !t->exited && !t->host_owned;
    pthread_mutex_unlock(&G);
    return n;
}
uint32_t thr_cur_handle(void) { thr_t *t = pthread_getspecific(g_keythr); return t ? t->handle : 0; }   // Only reads TSD, usable in a signal handler
// State dump (called from crash.c on watchdog / crash; read-only, takes no lock): what each guest thread is waiting on and where its most recent SVC was issued from
// During a state dump, take the backtrace of other guest threads: suspend → read registers → walk the frame pointer chain (both guest code and gate blocks keep the x29 chain) → resume; only main / sdk frames are printed
static void thr_bt(thr_t *t) {
    if (!t->mport || t->exited || t->mport == plat_thread_self()) return;
    if (plat_thread_suspend(t->mport)) return;
    plat_regs_t st;
    if (!plat_thread_get_regs(t->mport, &st)) {
        // Threads not waiting in a system call (running guest code, possibly spinning on a condition): print the callee-saved registers x19–x28, plus 128 bytes of the memory pointed to by each of x19 / x20.
        // A thread spinning on a condition is told apart by its callee-saved registers (often the object it waits on) and the memory they point to
        if (t->wkind == 0) { char rl[400]; int q = snprintf(rl, sizeof rl, "[dm]   %#x registers pc=", t->handle); uint64_t pc = st.pc; module_t *pm = module_of((void *)pc);
            q += pm ? snprintf(rl + q, sizeof rl - q, "%s+%#llx", pm->name, pc - (uint64_t)pm->base) : snprintf(rl + q, sizeof rl - q, "%#llx", pc);
            for (int i = 19; i <= 28; i++) q += snprintf(rl + q, sizeof rl - q, " x%d=%#llx", i, st.x[i]);
            fprintf(stderr, "%s\n", rl);
            for (int i = 19; i <= 20; i++) { uint8_t raw[128]; uint64_t a = st.x[i];
                if (a < 0x100000000ull || plat_mem_read(a, raw, sizeof raw)) continue;
                char hx[420]; int h = 0; for (int k = 0; k < 128; k += 4) h += snprintf(hx + h, sizeof hx - h, "%08x ", *(uint32_t *)(raw + k));
                uint64_t vt = *(uint64_t *)raw; module_t *vm_ = module_of((void *)vt); char vs[64] = ""; if (vm_) snprintf(vs, sizeof vs, " (first 8 bytes = %s+%#llx)", vm_->name, vt - (uint64_t)vm_->base);
                fprintf(stderr, "[dm]   %#x x%d → 128 bytes from %#llx%s: %s\n", t->handle, i, a, vs, hx); } }
        uint64_t fp = st.fp, lr = st.lr;
        // Threads running guest code: print the 1 KiB above the stack top as is (the registers saved by the outer frames are in there, so the wait object and resource address can be recovered afterwards)
        if (t->wkind == 0 && module_of((void *)st.pc)) { uint64_t sp = st.sp, stk[128];   // Printed only if pc is inside a guest module: a thread in sleep / yield has its pc in a system library, and the stack is not worth looking at
            if (sp > 0x100000000ull && !plat_mem_read(sp, stk, sizeof stk))
                for (int r = 0; r < 128; r += 8) fprintf(stderr, "[dm]   %#x stack sp+%#05x: %016llx %016llx %016llx %016llx %016llx %016llx %016llx %016llx\n", t->handle, r * 8,
                        stk[r], stk[r + 1], stk[r + 2], stk[r + 3], stk[r + 4], stk[r + 5], stk[r + 6], stk[r + 7]); }
        char line[1024]; int p = snprintf(line, sizeof line, "[dm]   %#x backtrace:", t->handle), nf = 0;
        for (int k = 0; k < 64 && fp && nf < 20 && p < (int)sizeof line - 40; k++) {
            module_t *m = module_of((void *)lr);
            if (m) { p += snprintf(line + p, sizeof line - p, " %s+%#llx", m->name, lr - (uint64_t)m->base); nf++; }
            uint64_t fr[2];
            if (plat_mem_read(fp, fr, 16) || fr[0] <= fp) break;
            fp = fr[0]; lr = fr[1];
        }
        fprintf(stderr, "%s\n", line);
    }
    plat_thread_resume(t->mport);
}
__attribute__((weak)) void dm_audren_dump(void);   // hle_audren.c (a unit that links this file without it has none)
// the crash dump's line for the thread that crashed (crash.c): its handle and name, the guest code that called the host last (the last SVC's return
// address as module+offset: with pc in the host or a driver, the nearest game code) and its last eight SVCs, oldest first. 0 on a thread that is no guest thread
int svc_thread_crashed(char *b, size_t n) {
    thr_t *t = pthread_getspecific(g_keythr);
    if (!t) return 0;
    char nb[32]; module_t *m = module_of((void *)t->last_lr);
    int q = m ? snprintf(b, n, "thread %#x '%s', last svc %#x from %s+%#llx, last svcs", t->handle, thr_name(t, nb, sizeof nb), t->last_svc, m->name, (unsigned long long)(t->last_lr - (uint64_t)m->base))
              : snprintf(b, n, "thread %#x '%s', last svc %#x from %#llx, last svcs", t->handle, thr_name(t, nb, sizeof nb), t->last_svc, (unsigned long long)t->last_lr);
    for (unsigned i = t->nsvcs > 8 ? t->nsvcs - 8 : 0; i < t->nsvcs && q > 0 && q < (int)n - 6; i++) q += snprintf(b + q, n - q, " %#x", t->svcs[i & 7]);
    if (!t->nsvcs && q > 0 && q < (int)n - 6) snprintf(b + q, n - q, " none");
    return 1;
}

void svc_thread_dump(void) {
    static const char *kinds[] = {"running/not waiting", "mutex", "condvar", "address", "sync object"};
    int nh = 0; for (int i = 1; i < MAX_H; i++) nh += g_h[i].type != O_FREE;
    fprintf(stderr, "[dm] handle table use %d / %d, threads created so far %llu\n", nh, MAX_H, g_next_id - 0x51);
    fprintf(stderr, "[dm] same-core handoffs %llu, total %.1f ms\n", (unsigned long long)g_preempt_n, g_preempt_ns / 1e6);
    if (dm_audren_dump) dm_audren_dump();   // the audio renderer's state; its render thread (host-created, listed below) is what a stalled audio clock hangs on
    for (thr_t *t = g_all; t; t = t->all) {
        module_t *m = module_of((void *)t->last_lr);
        // Thread name: SDK ThreadType+0x1a0 is the name pointer (ThreadManager::SetInitialThreadNameUnsafe 0x34a2a4); x2 of CreateThread = ThreadType*
        char nb[32]; const char *nm = thr_name(t, nb, sizeof nb);
        double cpu = -1;
        if (t->mport && !t->exited) { int64_t us = plat_thread_cpu_us(t->mport); if (us >= 0) cpu = us / 1e6; }
        char own[96] = ""; if (t->wkind == 1 && t->waddr) { uint32_t w = 0;   // 0x40000000 | Lock wait: lock word = owner handle | 0x40000000
            if (!plat_mem_read(t->waddr, &w, 4)) snprintf(own, sizeof own, " owner %#x", w & ~WAITERS_BIT); }
        if (t->wkind == 2 && t->waddr) { uint32_t w = 0, k = 0;              // Condition wait: current values of the associated lock word and the condition key (the deadlock dump lacked this item)
            plat_mem_read(t->waddr, &w, 4); plat_mem_read(t->wkey, &k, 4);
            snprintf(own, sizeof own, " lock word %#x condvar key %#llx=%#x wait #%llu", w, t->wkey, k, (unsigned long long)t->wseq); }   // wait #: the order the waiters arrived in, which SignalProcessWideKey wakes them in at equal priority
        uint8_t raw[64];                                                   // Raw 64 bytes of the object being waited on (the structure holding the read-write lock / condition variable): to see the counts and the owner
        int have_raw = (t->wkind == 1 || t->wkind == 2 || t->wkind == 3) && t->waddr && !plat_mem_read(t->waddr & ~0xfull, raw, 64);
        char life[96]; uint64_t nowns = now_ns();
        if (t->exited) snprintf(life, sizeof life, " created at tick %u, exited at tick %u (%.1f s ago)", t->born_tick, t->exit_tick, (nowns - t->exit_ns) / 1e9); else if (!t->born_ns) snprintf(life, sizeof life, " present since process start"); else snprintf(life, sizeof life, " created at tick %u (%.1f s ago)", t->born_tick, (nowns - t->born_ns) / 1e9);
        fprintf(stderr, "[dm] thread %#x '%s'%s priority %d core %d mask %#llx CPU %.2fs svc %llu %s%s%s waits:%s addr=%#llx%s last svc %#x lr=%s+%#llx\n", t->handle, nm, t->host_owned ? " (host-created)" : "", t->prio, t->core, (unsigned long long)t->mask,   // host-created marked
                cpu, t->nsvc, t->exited ? "exited" : "", t->started ? "" : "not started", life, kinds[t->wkind & 7], t->waddr, own, t->last_svc,
                m ? m->name : "?", m ? t->last_lr - (uint64_t)m->base : t->last_lr);
        if (have_raw) { char hx[200]; int q = 0; for (int i = 0; i < 64; i += 4) q += snprintf(hx + q, sizeof hx - q, "%08x ", *(uint32_t *)(raw + i));
                        fprintf(stderr, "[dm]   %#x waited-for object, 64 bytes from %#llx: %s\n", t->handle, t->waddr & ~0xfull, hx); }
        // what a frozen game's dump did not say (a hunt for a lost wake-up had only "waits: condvar" and "sync object addr=0" to go on).
        //   wait:    how long the thread has waited and with what timeout; for WaitSynchronization each handle, its kind and whether it is signalled now (a waiter
        //            parked on a signalled object is a lost wake-up, there on the page), and a cancel left pending;
        //   sched:   what the same-core handoff makes of the thread: whether it counts as runnable (and why not), whose handoffs it is part of, and the thread its
        //            own handoff is waiting for (a waker held for good shows here);
        //   history: its last synchronisation SVCs, newest first (svc_thread): age, SVC, x0, x1, result, time blocked, who ended the wait (0 = a host thread or
        //            the timeout), threads it woke or moved to a mutex's queue. "0x1d ... made 0" just before the freeze is a signal that reached nobody
        if (!t->exited && t->started) {
            char ln[1500]; int q = 0;
            if (t->wkind) {
                q = snprintf(ln, sizeof ln, "waiting %.3f s, timeout ", (nowns - t->w_t0) / 1e9);
                q += t->w_ns < 0 ? snprintf(ln + q, sizeof ln - q, "none") : snprintf(ln + q, sizeof ln - q, "%.3f ms", t->w_ns / 1e6);
                if (t->wkind == 4) { const uint32_t *whs = t->whs; int whn = t->whn; uint32_t hv[16];
                    if (whn > 16) whn = 16;
                    if (whs && whn > 0 && !plat_mem_read((uint64_t)(uintptr_t)whs, hv, (size_t)whn * 4)) for (int i = 0; i < whn && q < (int)sizeof ln - 80; i++) {
                        unsigned k = hv[i] - 0x1000; int ty = k > 0 && k < MAX_H ? g_h[k].type : -1; void *o = ty > 0 ? g_h[k].obj : NULL;
                        if (ty == O_EVENT_R && o) q += snprintf(ln + q, sizeof ln - q, "; handle %#x event %p signalled %d", hv[i], o, ((event_t *)o)->signaled);
                        else if (ty == O_THREAD && o) q += snprintf(ln + q, sizeof ln - q, "; handle %#x thread exited %d", hv[i], ((thr_t *)o)->exited);
                        else q += snprintf(ln + q, sizeof ln - q, "; handle %#x of no waitable kind (%d)", hv[i], ty); } }
                fprintf(stderr, "[dm]   %#x wait: %s%s\n", t->handle, ln, t->cancel ? "; a cancel is pending" : "");
            }
            q = snprintf(ln, sizeof ln, "%s", thr_runnable(t) ? "runnable" : "not runnable");
            if (t->sleeping) q += snprintf(ln + q, sizeof ln - q, ", sleeping");
            if (t->native_wait) q += snprintf(ln + q, sizeof ln - q, ", in a native wait (depth %d)", t->native_wait);
            if (t->pause_req) q += snprintf(ln + q, sizeof ln - q, ", pause asked for by %s (%s)", t->world ? "a stop of all threads" : "the game", t->paused ? "stopped" : "not stopped yet");
            if (t->host_work && *t->host_work) q += snprintf(ln + q, sizeof ln - q, ", in host GPU work");
            if (t->cancel && !t->wkind) q += snprintf(ln + q, sizeof ln - q, ", a cancel is pending");
            for (int i = 0; i < t->nhand && i < 4; i++) { thr_t *by = t->hand[i].by; int live = 0; uint32_t bh = 0;
                for (thr_t *u = g_all; u; u = u->all) if (u == by) { bh = u->handle; live = atomic_load(&u->hand_epoch) == t->hand[i].epoch; break; }
                q += snprintf(ln + q, sizeof ln - q, ", in the handoff of %#x (%s)", bh, live ? "under way" : "over"); }
            if (t->yield_pending || t->held_by) q += snprintf(ln + q, sizeof ln - q, ", its own handoff %s %#x", t->held_by ? "waits for" : "is pending, last waited for", t->held_by);
            if (t->wkind || !thr_runnable(t) || t->nhand || t->yield_pending || t->held_by || t->cancel) fprintf(stderr, "[dm]   %#x sched: %s\n", t->handle, ln);
            q = 0; ln[0] = 0;
            for (unsigned i = 0; i < 8 && i < t->nhist && q < (int)sizeof ln - 160; i++) { unsigned k = (t->nhist - 1 - i) & 7;
                q += snprintf(ln + q, sizeof ln - q, " | -%.3fs %#x(%#llx, %#llx) = %#x", (nowns - t->hist[k].t) / 1e9, t->hist[k].svc, (unsigned long long)t->hist[k].a0, (unsigned long long)t->hist[k].a1, t->hist[k].res);
                if (t->hist[k].dur) q += snprintf(ln + q, sizeof ln - q, " blocked %.3f ms ended by %#x", t->hist[k].dur / 1e6, t->hist[k].by);
                if (t->hist[k].svc == 0x11 || t->hist[k].svc == 0x1B || t->hist[k].svc == 0x1C || t->hist[k].svc == 0x1D || t->hist[k].svc == 0x35 || t->hist[k].n) q += snprintf(ln + q, sizeof ln - q, " made %u", t->hist[k].n); }
            if (q) fprintf(stderr, "[dm]   %#x history (age, svc(x0, x1) = result; of %u):%s\n", t->handle, t->nhist, ln);
        }

        // A thread in an SVC: the guest code that called it, from its stack. Engines built without frame pointers (Batman: Arkham Knight's Unreal Engine 3) leave the frame-pointer backtrace
        // at the SVC wrapper, so the words of its stack that point into a module are listed, nearest first, with x19-x28. The gate block's sp (regs[99]) holds the x29 / x30 the block
        // pushed (x30 = the return address into the wrapper's caller, which the backtrace skips: the wrappers are leaf functions), the guest stack at the SVC follows at +16.
        // Read page by page up to the first unreadable one: a thread waiting near its stack top (a shallow worker) has PROT_NONE stack region above it, and one read would fail whole
        uint64_t *sr = atomic_load(&t->svc_regs);
        if (sr && t->wkind) { uint64_t stk[160]; size_t got = 0; uint64_t sa = sr[99], pg = plat_page_size();
            while (got < sizeof stk) { size_t n = sizeof stk - got, room = pg - ((sa + got) & (pg - 1)); if (n > room) n = room;
                if (plat_mem_read(sa + got, (uint8_t *)stk + got, n)) break;
                got += n; }
            if (got >= 16 && atomic_load(&t->svc_regs) == sr) {   // still in that SVC: the words are its stack, not a later frame's
                char sl[1100]; int q = snprintf(sl, sizeof sl, "[dm]   %#x guest stack:", t->handle), nfr = 0;
                for (int i = 0; i < (int)(got / 8) && nfr < 16 && q < (int)sizeof sl - 40; i++) { module_t *m2 = module_of((void *)stk[i]);
                    if (m2 && stk[i] - (uint64_t)m2->base < m2->text_end) { q += snprintf(sl + q, sizeof sl - q, " [%d]%s+%#llx", i * 8, m2->name, stk[i] - (uint64_t)m2->base); nfr++; } }
                q += snprintf(sl + q, sizeof sl - q, " | x19=%#llx x20=%#llx x21=%#llx x22=%#llx x23=%#llx x24=%#llx x25=%#llx x26=%#llx x27=%#llx x28=%#llx", sr[19], sr[20], sr[21], sr[22], sr[23], sr[24], sr[25], sr[26], sr[27], sr[28]);
                fprintf(stderr, "%s\n", sl); } }
        thr_bt(t);
    }
    // Threads created by the host itself (graphics present, audio, movie decoding, etc.): not in the guest thread table, enumerated as mach threads, the first 12 frames symbolized with dladdr
    plat_thread_t *ths; unsigned nth = 0;
    if (!plat_threads(&ths, &nth)) {
        for (unsigned i = 0; i < nth; i++) {
            int guest = 0; for (thr_t *t = g_all; t; t = t->all) if (t->mport == ths[i]) { guest = 1; break; }
            char tname[40] = "";
            if (!guest) { char cp[64], nm[32] = ""; snprintf(cp, sizeof cp, "/proc/self/task/%u/comm", (unsigned)ths[i]); int cfd = open(cp, O_RDONLY);   // its name (vk-replay, vk-enc ...), read before it is suspended
              if (cfd >= 0) { ssize_t k = read(cfd, nm, sizeof nm - 1); close(cfd); if (k > 0) { nm[k] = 0; nm[strcspn(nm, "\n")] = 0; snprintf(tname, sizeof tname, " '%s'", nm); } } }
            if (!guest && ths[i] != plat_thread_self() && !plat_thread_suspend(ths[i])) {
                plat_regs_t st;
                if (!plat_thread_get_regs(ths[i], &st)) {
                    char line[1200]; int p = snprintf(line, sizeof line, "[dm] host thread %#x:", (unsigned)ths[i]);
                    p += snprintf(line + p, sizeof line - p, "%s", tname);
                    uint64_t fp = st.fp, pc = st.pc;
                    for (int k = 0; k < 12 && p < (int)sizeof line - 80; k++) {
                        Dl_info di; module_t *m = module_of((void *)pc);
                        if (!m && pc >> 39) pc &= (1ull << 39) - 1;   // a return address signed by pointer authentication: its high bits are the code, not the address (39-bit user addresses)
                        if (m) p += snprintf(line + p, sizeof line - p, " %s+%#llx", m->name, pc - (uint64_t)m->base);
                        else if (dladdr((void *)pc, &di) && di.dli_sname) p += snprintf(line + p, sizeof line - p, " %s+%#lx", di.dli_sname, (unsigned long)(pc - (uint64_t)di.dli_saddr));
                        else if (dladdr((void *)pc, &di) && di.dli_fname && di.dli_fbase) { const char *b = strrchr(di.dli_fname, '/'); p += snprintf(line + p, sizeof line - p, " %s+%#lx", b ? b + 1 : di.dli_fname, (unsigned long)(pc - (uint64_t)di.dli_fbase)); }   // a stripped library: its offset, for addr2line on the unstripped one
                        else p += snprintf(line + p, sizeof line - p, " %#llx", pc);
                        uint64_t fr[2];
                        if (!fp || plat_mem_read(fp, fr, 16) || fr[0] <= fp) break;
                        fp = fr[0]; pc = fr[1];
                    }
                    fprintf(stderr, "%s\n", line);
                }
                plat_thread_resume(ths[i]);
            }
        }
        plat_threads_release(ths, nth);
    }
}

// Same-core wake handoffs apply to every game. core_preempt additionally checks
// already-runnable peers after every thread SVC; DM_CORE_PREEMPT overrides that option.
// These are cooperative boundaries, not an asynchronous guest-core scheduler.
static int svc_thread_impl(int num, uint64_t *regs);
// Yield back-off: on the Switch a yield with nothing else runnable costs nothing, but a guest loop that polls the tick and yields (Three Houses' frame limiter main+0x5be430 waited out each 33 ms frame this way:
// 228,105 yields per frame on an iPhone, a P-core at full clock) becomes a host busy spin. A run of yields with no other SVC between them (and no progress, thr_yield) is let through as plain sched_yield for its first 2 ms;
// after that each yield sleeps an eighth of the run so far, between 10 and 250 µs (a 23 ms limiter wait: about 90 sleeps instead of 200k yields, ending at most 250 µs late; idle workers polling for jobs the same).
// The back-off used to start after 200 µs: that also caught Tears of the Kingdom's main thread waiting for its ModuleSystem workers (about 350 yields a frame, runs of a few hundred µs on the
// frame's critical path). A sleep that overran the moment the workers finished pushed frames past 33 ms, and the game then drops itself to present interval 3 (20 fps) for a while:
// Mac frame p95 34.5 → 41 ms with 7 drops per 300 frames; on the iPhone the threads also looked idle to the performance controller, which kept them on efficiency cores at 1.5 GHz.
// Waits under 2 ms are handoffs between threads that do work; waits beyond it are limiters and idle polls (a wait while no other guest thread works backs off sooner: yield pacing, below). Returns the sleep for a yield whose run started `run_ns` ago (0 = plain yield).
// DM_SPIN=backoff=0 turns it off; DM_SPIN=backoff=<cap µs>[:<start µs>] sets the cap and the run length after which it starts (default 250:2000)
// DM_SPIN is a comma list: 0 (the spin gate returns at once), poll=<µs>, backoff=0|<cap µs>[:<start µs>], pace=0 (no yield pacing, for an A/B run)
static struct { int init, gate_off, pace_off; long long poll_us; char backoff[32]; } g_spincfg = { .poll_us = -1 };
static void spin_env(void) {
    if (g_spincfg.init) return;
    const char *e = getenv("DM_SPIN"); if (!e) { g_spincfg.init = 1; return; }
    char spec[128]; strlcpy(spec, e, sizeof spec); char *sv = NULL;
    for (char *t = strtok_r(spec, ",", &sv); t; t = strtok_r(NULL, ",", &sv)) {
        if (!strcmp(t, "0")) g_spincfg.gate_off = 1;
        else if (!strncmp(t, "poll=", 5)) g_spincfg.poll_us = strtoll(t + 5, 0, 10);
        else if (!strncmp(t, "backoff=", 8)) strlcpy(g_spincfg.backoff, t + 8, sizeof g_spincfg.backoff);
        else if (!strcmp(t, "pace=0")) g_spincfg.pace_off = 1;
    }
    g_spincfg.init = 1;
}
#define SPIN_GAP_NS 20000   // a wait goes on while at most this much guest work comes between its steps (spin gates, short timed waits, yield_others_idle)
static int64_t g_yb_cap = -1, g_yb_start = 2000000;
static void yield_backoff_init(void) {
    if (g_yb_cap >= 0) return;
    spin_env(); const char *e = g_spincfg.backoff; int64_t cap = 250000;
    if (e && *e) { cap = atoll(e) * 1000; const char *c = strchr(e, ':'); if (c) g_yb_start = atoll(c + 1) * 1000; }
    if (!cap) LOG("DM_SPIN backoff=0: no back-off on repeated yields (plain sched_yield spin)"); else if (e && *e) LOG("DM_SPIN backoff: back off after %lld µs of repeated yields, sleeping at most %lld µs at a time", (long long)(g_yb_start / 1000), (long long)(cap / 1000));
    g_yb_cap = cap;
}
// The sleep for a wait that has lasted run_ns once it backs off: an eighth of the wait so far, between 10 µs and the cap
static uint64_t yield_sleep_ns(uint64_t run_ns) {
    uint64_t s = run_ns / 8; if (s < 10000) s = 10000;
    return s < (uint64_t)g_yb_cap ? s : (uint64_t)g_yb_cap;
}
static uint64_t yield_backoff_ns(uint64_t run_ns) {
    yield_backoff_init();
    if (!g_yb_cap || run_ns < (uint64_t)g_yb_start) return 0;
    return yield_sleep_ns(run_ns);
}
static _Atomic uint64_t g_y_n, g_y_bo, g_y_early, g_y_paced, g_y_per, g_y_rep;   // yields, back-off sleeps, those taken before the start (no other guest thread busy), paced waits, the last learned period, the last report (yield_report)
// sched_yield, or a short sleep (bo ns)
static void yield_sleep(thr_t *me, uint64_t bo) {
    if (bo) { me->nbackoff++; atomic_fetch_add_explicit(&g_y_bo, 1, memory_order_relaxed); me->sleeping = 1; handoff_notify_unlocked(me); struct timespec ts = {0, (long)bo}; nanosleep(&ts, 0); me->sleeping = 0; }
    else sched_yield();
}
// sched_yield, or a short sleep once the wait has lasted run_ns past the back-off's start (spin gates)
static void yield_for(thr_t *me, uint64_t run_ns) { yield_sleep(me, yield_backoff_ns(run_ns)); }
// Yield pacing (DM_SPIN=pace=0 turns both parts off, for an A/B run). The 2 ms start keeps handoffs between working threads on time, but a wait with no other guest thread at
// work cannot be one: nothing in the game can end it but time, a host thread (audio, the GPU) or another thread's wakeup. Three Houses' frame limiter is such a wait (main+0x5be430,
// yield and read the tick until 16.68 ms have passed since the last frame end; its render thread waits in TimedWaitEvent meanwhile): about 9,700 plain yields a frame before the
// back-off began, 0.9 to 1.2 W of CPU on the Mac against 0.14 to 0.42 W with a per-build cut that made it sleep, and frames 16.73 ms instead of 16.68, as the last 250 µs sleep
// overran the deadline. 1) Once a run has lasted YIELD_IDLE_NS and no other guest thread is busy (yield_others_idle), it backs off at once, with the same sleeps (an eighth of the
// wait so far, so a wait ends at most about 12.5% late, plus the host's timer slack). Tears of the Kingdom's main thread, which waits for its working ModuleSystem threads, is
// not idle and keeps the 2 ms start. 2) A wait at a yield of 1 ms or more that comes back with the same registers at a steady period (a frame limiter) has a deadline the host can
// learn: the previous wait's end plus the shortest of the last periods. The back-off's sleeps stop YIELD_PACE_GUARD_NS before it and the thread yields plainly until that much
// after it, then backs off again. Pacing only ever shortens a sleep, so it cannot make a wait end later
#define YIELD_IDLE_NS 50000
#define YIELD_LEARN_NS 1000000
#define YIELD_PACE_GUARD_NS 150000
static int yield_pace_on(void) {
    static int on = -1;
    if (on < 0) { spin_env(); on = !g_spincfg.pace_off; if (!on) LOG("DM_SPIN pace=0: yields back off only after 2 ms and never pace to a learned deadline"); }
    return on;
}
// Whether no guest thread other than me is busy: each one blocks, sleeps, waits in host code, waits at a yield or a spin gate (ypoll_until), or is the host's own. Looked up at most
// every 100 µs per thread (it takes G)
static int yield_others_idle(thr_t *me, uint64_t now) {
    if (me->ychk_ns && now - me->ychk_ns < 100000) return me->ychk_idle;
    int idle = 1;
    pthread_mutex_lock(&G);
    for (thr_t *t = g_all; t && idle; t = t->all)
        if (t != me && t->started && !t->exited && !t->host_owned && thr_runnable(t) && atomic_load_explicit(&t->ypoll_until, memory_order_relaxed) <= now) idle = 0;
    pthread_mutex_unlock(&G);
    me->ychk_ns = now; me->ychk_idle = idle;
    return idle;
}
// A wait at a yield ended at `end` with the caller's registers `sig`: learn the period of waits that recur with the same registers
static void yield_learn(thr_t *me, uint64_t sig, uint64_t end) {
    uint64_t p = end - me->lw_end;
    if (sig == me->lw_sig && me->lw_end && end > me->lw_end && p >= 2000000 && p <= 100000000) me->lw_per[me->lw_n++ & 3] = p;
    else me->lw_n = 0;
    me->lw_sig = sig; me->lw_end = end;
}
// One step of a wait at a yield whose run began at me->yrun_t0
static void yield_wait(thr_t *me, uint64_t sig, uint64_t now) {
    uint64_t run = now - me->yrun_t0, bo = yield_backoff_ns(run);
    if (g_yb_cap && yield_pace_on()) {
        if (!bo && run >= YIELD_IDLE_NS && yield_others_idle(me, now)) { bo = yield_sleep_ns(run); atomic_fetch_add_explicit(&g_y_early, 1, memory_order_relaxed); }
        if (bo && me->lw_n >= 3 && sig == me->lw_sig) {
            uint64_t per = me->lw_per[0]; for (unsigned i = 1; i < (me->lw_n < 4 ? me->lw_n : 4); i++) if (me->lw_per[i] < per) per = me->lw_per[i];
            uint64_t dl = me->lw_end + per;
            if (now + YIELD_PACE_GUARD_NS < dl) { if (now + bo + YIELD_PACE_GUARD_NS > dl) bo = dl - YIELD_PACE_GUARD_NS - now; }
            else if (now < dl + YIELD_PACE_GUARD_NS) bo = 0;
            if (me->lw_paced != me->yrun_t0) { me->lw_paced = me->yrun_t0; atomic_fetch_add_explicit(&g_y_paced, 1, memory_order_relaxed); atomic_store_explicit(&g_y_per, per, memory_order_relaxed); }
        }
    }
    yield_sleep(me, bo);
}
// Every 30 s, from a yielding thread: the yields and how they waited, and the process's CPU time (Android has no power line; this one proves which back-off runs)
static void yield_report(uint64_t now) {
    uint64_t last = atomic_load_explicit(&g_y_rep, memory_order_relaxed);
    if (!last) { atomic_compare_exchange_strong(&g_y_rep, &last, now); return; }
    if (now - last < 30000000000ull || !atomic_compare_exchange_strong(&g_y_rep, &last, now)) return;
    static uint64_t pn, pbo, pe, pp, pcpu; struct timespec ts; uint64_t cpu = 0;
    if (!clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts)) cpu = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
    uint64_t n = atomic_load(&g_y_n), bo = atomic_load(&g_y_bo), e = atomic_load(&g_y_early), p = atomic_load(&g_y_paced), per = atomic_load(&g_y_per);
    double s = (now - last) / 1e9;
    LOG("yields last %.0f s: %llu, back-off sleeps %llu (%llu before 2 ms: no other guest thread busy), waits paced to a learned period %llu (last %.2f ms)%s; process CPU %.0f%% (100 = one core)",
        s, (unsigned long long)(n - pn), (unsigned long long)(bo - pbo), (unsigned long long)(e - pe), (unsigned long long)(p - pp), per / 1e6, yield_pace_on() ? "" : " [DM_SPIN pace=0]",
        pcpu && cpu > pcpu ? (cpu - pcpu) / 1e7 / s : 0);
    pn = n; pbo = bo; pe = e; pp = p; pcpu = cpu;
}
// One yield SVC of the calling thread (me may be NULL); regs = the guest registers at the SVC.
// A run of yields is a wait only while the loop makes no progress: it also starts again when the caller's callee-saved registers x19–x28 differ from the last yield's. The SDK's
// YieldThread reaches the SVC through tail branches only (SDK 20: nn::os::YieldThread → ThreadManagerImplByHorizon::YieldThread, mov x0,#-1 → the svc stub), so they are the loop's own:
// a poll keeps its pointers and deadline there (Three Houses' limiter: x19 points at the last frame end, x23 is the target, the time passed is in x8; Galaxy 2's Hagi sleep poll keeps
// its state behind x19), while a loop that yields between steps of work moves its counters, and such a yield returns at once, with no host call, as one with no other thread of its
// priority to run does on the Switch. Animal Crossing: New Horizons' SaveProc builds a new island in grid walks that yield once per cell (main+0x157d020, cell x and y in w21 / w20):
// with the back-off each yield slept 250 µs, about 2,600 cells a second, and the screen stayed black with the loading icon for 77 s after the opening movie (now about 10 s).
// Breath of the Wild's PlacementMgr and RadarMgr yield once per item of their batches too (a list pointer and a count move; RadarMgr's batch is 94,263 items, which the back-off
// stretched to about 30 s): standing outdoors on the Mac, CPU energy 0.35–0.74 → 0.21–0.34 W at 60 fps, CPU 76–83% → 96–106% of a core, frame interval p99 19 → 20–21 ms.
// With sched_yield on each such yield (about 200,000 a second) it was 108–121% of a core and 0.38–0.70 W.
// A loop that waits at two yields comes back to the registers of the yield before last: Hades' NetworkPollThread (main+0x27aaa0) yields between its passes (w23 = 0) and once
// in each pass's wait for the nifm request (w23 = 2,000, its retry count), and spun a host core as one that moved on at every yield
static void thr_yield(thr_t *me, const uint64_t *regs) {
    if (!me) { sched_yield(); return; }
    uint64_t y0 = now_ns(), sig = 0xcbf29ce484222325ull;
    for (int i = 19; i <= 28; i++) sig = (sig ^ regs[i]) * 0x100000001b3ull;
    int moved = me->yrun_svc + 1 == me->nsvc && me->yrun_sig != sig && me->yrun_sig2 != sig;   // the loop moved on since its last two yields
    me->nyield++; atomic_fetch_add_explicit(&g_y_n, 1, memory_order_relaxed);
    if (me->yrun_svc + 1 != me->nsvc || moved) {   // a new run: the last one ended at the last yield's return (yield pacing learns from waits that a yield began)
        if (me->yrun_t0 == me->yrun_t0_y && me->poll_ret >= me->yrun_t0 + YIELD_LEARN_NS) yield_learn(me, me->yrun_sig, me->poll_ret);
        me->yrun_t0 = me->yrun_t0_y = y0;
    }
    me->yrun_svc = me->nsvc; me->yrun_sig2 = me->yrun_sig; me->yrun_sig = sig;
    if (!moved) yield_wait(me, sig, y0);
    me->poll_ret = now_ns();
    atomic_store_explicit(&me->ypoll_until, !moved && me->poll_ret - me->yrun_t0 >= YIELD_IDLE_NS ? me->poll_ret + SPIN_GAP_NS : 0, memory_order_relaxed);
    yield_report(me->poll_ret);
}
// Spin waits (patch_nso.py "Spin waits"): a guest loop that polls memory with no SVC, which the rewriter has made go through a spin gate on every pass after the first. On the Switch
// such a poll costs nothing while another thread of its core has work (a higher-priority one preempts it); here it takes a host core from the threads doing the work: Paper Mario:
// The Thousand-Year Door's three job workers (main+0xa8e680) spun at 94% of a core each in Rogueport on an iPhone, which ran at 24 fps. The gate alone slows the poll down, and on the
// Mac that was the whole gain (the workers' CPU fell about tenfold, see peanuts-docs/development/development.md): most waits are short handoffs between workers. A wait (passes with no SVC between them
// and at most SPIN_GAP_NS of guest work between two) therefore polls on for its first DM_SPIN poll= µs (2000, the yield back-off's start), and then sleeps as a run of yields does
// (yield_backoff_ns, DM_SPIN backoff=), which leaves the core to the threads doing the work. A sched_yield on every pass instead (DM_SPIN=poll=0) raised the Mac's frame p95 by 2-5 ms,
// as a yield there hands the core to other processes. DM_SPIN=0: no sleeps either. gate = the gate's address, site = the loop head (module offset)
void dm_spin_wait(uint64_t gate, uint64_t site) {
    static int on = -1; static uint64_t poll_ns;
    if (on < 0) { spin_env(); poll_ns = (uint64_t)(g_spincfg.poll_us >= 0 ? g_spincfg.poll_us : 2000) * 1000; on = !g_spincfg.gate_off;
                  if (!on) LOG("DM_SPIN=0: spin waits do not yield or sleep"); else if (g_spincfg.poll_us >= 0) LOG("DM_SPIN poll: spin waits poll for %llu µs, then yield", (unsigned long long)(poll_ns / 1000)); }
    thr_t *me = pthread_getspecific(g_keythr);
    if (!me) return;
    uint64_t now = now_ns();
    if (me->srun_svc != me->nsvc || now - me->spin_ret > SPIN_GAP_NS) me->srun_t0 = now;   // a new wait
    me->srun_svc = me->nsvc; me->nspin++;
    if (site != me->spin_site || !me->spin_mod) { const module_t *m = module_of((void *)gate); me->spin_mod = m ? m->name : "?"; me->spin_site = site; }
    if (on && now - me->srun_t0 >= poll_ns) { me->nyield++; yield_for(me, now - me->srun_t0); }
    me->spin_ret = now_ns();
    atomic_store_explicit(&me->ypoll_until, me->spin_ret - me->srun_t0 >= YIELD_IDLE_NS ? me->spin_ret + SPIN_GAP_NS : 0, memory_order_relaxed);   // a waiting spin is not busy (yield_others_idle)
}
// Short timed waits as polls. A wait with a timeout under 20 µs (a condition variable, WaitSynchronization or WaitForAddress) that times out is a poll, as a SleepThread that short is
// (case 0x0B): Hyrule Warriors: Definitive Edition (KTGL, SDK 3.5.1) waits out its frames in two such loops, its main thread with TimedWaitEvent(30 ns) and SleepThread(1 µs) in turn
// (main+0x2acdc0; 3,400 passes a frame at 60 fps), its update thread with TimedWaitEvent(500 ns) alone (main+0x2ad224). The waits were SVCs between the yields, so every yield began a new run
// and the back-off never started: 4.6 W of CPU on the Mac in its first battle. Such a wait is now a step of the run of yields: it continues the run when the SVC before it was one of the
// run's steps and under SPIN_GAP_NS of guest work came after it (as for spin waits; a loop that works between its waits starts a new run each time), and once the run has lasted the
// back-off's start its timeout becomes the back-off's sleep (yield_backoff_ns), which, unlike the sleep, ends at once when the wait is signalled. The yields' register test does not
// apply: at the SVC the SDK's own frames hold the time left (SDK 3.5.1 InternalConditionVariableImplByHorizon::TimedWait, x21). → the timeout to wait with
static int64_t poll_wait_begin(int64_t ns) {
    if (ns <= 0 || ns >= 20000 || dm_detclock_enabled()) return ns;
    thr_t *me = pthread_getspecific(g_keythr); if (!me) return ns;
    uint64_t now = now_ns();
    if (me->yrun_svc + 1 != me->nsvc || now - me->poll_ret > SPIN_GAP_NS) me->yrun_t0 = now;   // a new run
    me->yrun_svc = me->nsvc;
    uint64_t bo = yield_backoff_ns(now - me->yrun_t0);
    if (bo <= (uint64_t)ns) return ns;
    me->nyield++; me->nbackoff++;   // counted as a yield that backed off (the power line)
    return (int64_t)bo;
}
// After the wait (ns: the guest's timeout): a signalled wait ends the run, the loop moves on
static void poll_wait_end(int64_t ns, int64_t r) {
    if (ns <= 0 || ns >= 20000 || dm_detclock_enabled()) return;
    thr_t *me = pthread_getspecific(g_keythr); if (!me) return;
    if (r == R_TIMEOUT) me->poll_ret = now_ns(); else me->yrun_svc = 0;
}
// The threads that yielded or passed through spin waits most since the last call (the power line every 300 frames, nvn_present.c): "handle name N (back-off sleeps M)", at most two,
// N the yields (spin wait passes that yielded among them), with the spin wait passes and the last one's site ("; spin passes K, last at main+0x…")
void dm_yield_top(char *out, size_t n) {
    thr_t *top[2] = {0}; uint64_t d[2] = {0}, b[2] = {0}, s[2] = {0}, r[2] = {0};
    pthread_mutex_lock(&G);
    for (thr_t *t = g_all; t; t = t->all) {
        uint64_t y = t->nyield - t->nyield_seen, bo = t->nbackoff - t->nbackoff_seen, sp = t->nspin - t->nspin_seen, k = y + sp;
        t->nyield_seen = t->nyield; t->nbackoff_seen = t->nbackoff; t->nspin_seen = t->nspin;
        if (k > r[0]) { top[1] = top[0]; d[1] = d[0]; b[1] = b[0]; s[1] = s[0]; r[1] = r[0]; top[0] = t; d[0] = y; b[0] = bo; s[0] = sp; r[0] = k; }
        else if (k > r[1]) { top[1] = t; d[1] = y; b[1] = bo; s[1] = sp; r[1] = k; }
    }
    size_t o = 0; char nb[32];
    for (int i = 0; i < 2 && top[i] && o < n; i++) {
        o += snprintf(out + o, n - o, "%s%#x '%s' %llu times (back-off sleeps %llu", i ? ", " : "", top[i]->handle, thr_name(top[i], nb, sizeof nb), (unsigned long long)d[i], (unsigned long long)b[i]);
        if (o < n && s[i]) o += snprintf(out + o, n - o, "; spin passes %llu, last at %s+%#llx", (unsigned long long)s[i], top[i]->spin_mod, (unsigned long long)top[i]->spin_site);
        if (o < n) o += snprintf(out + o, n - o, ")");
    }
    pthread_mutex_unlock(&G);
    if (!o && n) snprintf(out, n, "none");
}
// Sleep until dl (host monotonic ns) on time: macOS nanosleep / mach_wait_until carry timer slack; measured, 33 ms sleeps take about 36.4 ms, 5 ms take 6.1 ms, 1 ms take 1.26 ms (the same at any QoS).
// Metroid Dread's sound thread sleeps "33 ms minus this round's work" (main+0xf95b0), and on the host its period became 36.9 ms; cutscenes render a frame whenever the audio play position that thread updates moves, so they ran at about 27 fps (30 on the Switch).
// Each step sleeps only 3/4 of the remaining time (the slack is at most about 25%, so it never oversleeps), looping until within 20 µs: a 33 ms sleep takes about 4 system calls with an error of tens of microseconds, and nothing spins
static void sleep_precise(uint64_t dl) {
    for (int i = 0; i < 16; i++) {
        uint64_t now = now_ns(); if (now + 20000 >= dl) return;
        uint64_t rem = dl - now, s = rem < 100000 ? rem : rem - rem / 4;
        struct timespec ts = {(time_t)(s / 1000000000u), (long)(s % 1000000000u)}; nanosleep(&ts, 0);
    }
}
// A guest thread sleeps ns nanoseconds the way SleepThread does: on the guest clock under the deterministic clock, else on time (sleep_precise). Also for host hooks that stand for a
// call which blocks on hardware (hle_net.c: Poll / Select with nothing to wait on)
int dm_is_guest_thread(void) { return pthread_getspecific(g_keythr) != NULL; }   // a guest thread (a thread record): hle_os.c's suspend gate stops only these
__attribute__((weak)) void dm_guest_suspend_wait(void) {}   // hle_os.c's suspend gate; the unit tests that link this file without it never suspend
void dm_guest_sleep_ns(int64_t ns) {
    if (ns <= 0) return;
    dm_guest_suspend_wait();   // a suspended app does not sleep on host time (hle_os.c dm_guest_suspend); the host hooks that call this are not SVCs
    if (dm_detclock_enabled()) {
        uint64_t deadline = guest_ns() + (uint64_t)ns;
        while (guest_ns() < deadline) { struct timespec ts = {0, 1000000}; nanosleep(&ts, 0); }
        return;
    }
    thr_t *me = pthread_getspecific(g_keythr); if (me) { me->sleeping = 1; handoff_notify_unlocked(me); }
    sleep_precise(now_ns() + (uint64_t)ns);
    if (me) me->sleeping = 0;
}
// each thread's last eight synchronisation SVCs, for the state dump (svc_thread_dump): what it was called with, what it returned, when, how long it
// blocked, who ended the wait, and how many threads it woke or moved to a mutex's queue. A frozen game shows its last steps there: a signal that reached nobody,
// a wait that ended in a timeout, the wait a thread never came back from. Yields and sleeps are left out (a thread that polls would fill the list with them)
static int hist_svc(int num) {
    return num == 0x09 || num == 0x11 || num == 0x12 || num == 0x17 || num == 0x18 || num == 0x19 || num == 0x1A || num == 0x1B || num == 0x1C || num == 0x1D || num == 0x32 || num == 0x34 || num == 0x35;
}

static int wake_svc(int num) { return num == 0x11 || num == 0x1B || num == 0x1D || num == 0x35; }   // non-blocking wake SVCs (#299)
int svc_thread(int num, uint64_t *regs) {
    // the call's arguments, before the result overwrites them (the history above)
    thr_t *hme = hist_svc(num) ? pthread_getspecific(g_keythr) : NULL; uint64_t ha0 = regs[0], ha1 = regs[1]; uint32_t hn0 = 0;
    if (hme) { hn0 = hme->nmade; hme->w_dur = 0; hme->woke_by = 0; }
    g_in_wake_svc = wake_svc(num);   // #299
    int r = svc_thread_impl(num, regs);
    g_in_wake_svc = 0;               // #299
    if (hme) {   // written by the thread itself, read by the dump without a lock (a line of it may be half new)
        unsigned k = hme->nhist++ & 7;
        hme->hist[k].t = now_ns(); hme->hist[k].a0 = ha0; hme->hist[k].a1 = ha1; hme->hist[k].dur = hme->w_dur; hme->hist[k].res = (uint32_t)regs[0];
        hme->hist[k].by = hme->woke_by; hme->hist[k].svc = (uint16_t)num; hme->hist[k].n = (uint16_t)(hme->nmade - hn0);
    }
    thr_t *me = pthread_getspecific(g_keythr);
    // The default path hands off only after a wake. The optional broader mode
    // also checks peers that were already runnable, without serializing every
    // game's SVCs behind unrelated busy workers by default.
    if (me && (g_core_preempt || me->yield_pending)) {
        uint64_t t0 = now_ns(); int w = dm_yield_to_core_peers(g_core_preempt);
        if (w) { g_preempt_n++; g_preempt_ns += now_ns() - t0; }
    }
    if (me) {
        me->yield_pending = 0;
        if (me->wake_ts_pending && !(atomic_load(&me->svc_state) & 1)) { me->wake_ts_pending = 0; atomic_store(&me->hand_epoch_ns, now_ns()); }   // #299 (direct svc_thread callers without thr_svc_enter/leave)
        me->hand_epoch++;
    }   // the handoff is complete: threads this one made runnable no longer hold it
    return r;
}
static int svc_thread_impl(int num, uint64_t *regs) {
    { thr_t *me = pthread_getspecific(g_keythr); if (me) { me->last_svc = num; me->last_lr = regs[30]; me->nsvc++; me->svcs[me->nsvcs++ & 7] = (uint8_t)num; } }
    if (g_flag.thr && num != 0x0B) { thr_t *me = pthread_getspecific(g_keythr); LOG("[%#x] svc %#x x0=%#llx x1=%#llx x2=%#llx x3=%#llx", me ? me->handle : 0, num, regs[0], regs[1], regs[2], regs[3]); }
    switch (num) {
    case 0x08: {  // CreateThread(→w1 handle; x1 entry, x2 argument, x3 stack top, w4 priority, w5 core)
        int core = (int)regs[5] == -2 ? 0 : (int)regs[5];
        if (core < 0 || core > 3 || !(PROC_CORES >> core & 1)) { regs[0] = R_BAD_CORE; return 1; }   // Horizon: -1 and -3 too
        thr_t *t = calloc(1, sizeof *t);
        wait_cv_init(&t->cv); pthread_cond_init(&t->pcv, NULL);   // wait_cv_init (WAIT_CLOCK)
        t->entry = regs[1]; t->arg = regs[2]; t->stack_top = regs[3] & ~0xFull;
        // Core -2 (IdealCoreUseProcessValue) = the process's default ideal core (0 for this game), with an affinity mask of just that core - as in the Horizon kernel. It used to be recorded as -2 and GetCurrentProcessorNumber answered -2;
        //   SMBW's font engine picks its per-core engine slot by the current core number and crashed indexing with -2 (main +0x107dbc0, SequenceBackgroundWorker thread)
        t->prio = (int)regs[4]; t->core = core; t->mask = 1ull << t->core;
        t->born_ns = now_ns(); t->born_tick = dm_thread_tick_fn ? dm_thread_tick_fn() : 0;
        pthread_mutex_lock(&G); t->handle = h_new(O_THREAD, t); t->id = g_next_id++; pthread_mutex_unlock(&G);
        pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setstacksize(&a, 1 << 20);
        pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);   // Host resources are reclaimed on exit (the guest waits through the handle, no join)
        pthread_t pt; if (pthread_create(&pt, &a, thread_main, t)) die("pthread_create");
        pthread_attr_destroy(&a);
        // pthread_create writes its output without G; publish that value and the registry link together.
        pthread_mutex_lock(&G); t->pt = pt; t->all = g_all; g_all = t; pthread_mutex_unlock(&G);
        if (g_flag.thr) LOG("CreateThread h=%#x entry=%#llx arg=%#llx sp=%#llx prio=%d core=%d", t->handle, t->entry, t->arg, t->stack_top, t->prio, t->core);
        regs[0] = 0; regs[1] = t->handle; return 1;
    }
    case 0x09: {  // StartThread(w0)
        pthread_mutex_lock(&G);
        thr_t *t = h_get((uint32_t)regs[0], O_THREAD);
        if (t) {
            t->started = 1; pthread_cond_signal(&t->cv); note_runnable(t);
            thr_t *self = pthread_getspecific(g_keythr);
            if (self && self->yield_pending) { t->start_by = self; t->start_epoch = atomic_load(&self->hand_epoch); }   // this start holds its caller: dm_thread_service_request
        }
        pthread_mutex_unlock(&G);
        regs[0] = t ? 0 : R_BAD_HANDLE; return 1;
    }
    case 0x0A: thread_exit(cur()); return 1;
    case 0x0B: {  // SleepThread(x0 ns); 0/-1/-2 = the various kinds of yield
        int64_t ns = (int64_t)regs[0];
        // A sleep, and YieldToAnyThread (-2), which takes the thread off its core so that lower-priority threads run there, end its part in a handoff;
        // the other yields (0, -1) pass the core only to threads of its own priority or higher
        if (ns > 0 || ns == -2) { thr_t *me = pthread_getspecific(g_keythr); if (me && (me->nhand || atomic_load(&me->wake_by))) { pthread_mutex_lock(&G); hand_leave(me); pthread_mutex_unlock(&G); } }   // also clear wake_by (#299)
        if ((ns > 0 && dm_detclock_enabled()) || ns >= 20000) { uint64_t t0 = now_ns(); dm_guest_sleep_ns(ns); thr_t *me = pthread_getspecific(g_keythr); if (me) me->gsl_ns += now_ns() - t0; }
        // Yield (0 / -1 / -2), and sleeps shorter than 20 µs, which sleep_precise would return from at once: Super Mario Galaxy's Hagi polls with SleepThread(100 ns) (main+0x517c),
        // which kept a core at 100% (1.4 billion calls in 200 s); as yields they get the back-off below.
        // Count and time of the main thread's yields are recorded: a render task graph's "wait for everything to finish" is often pure polling + yield; measure how much of a frame it takes
        else thr_yield(pthread_getspecific(g_keythr), regs);
        return 1;
    }
    case 0x0C: { pthread_mutex_lock(&G); thr_t *t = h_get((uint32_t)regs[1], O_THREAD);
        regs[0] = t ? 0 : R_BAD_HANDLE; regs[1] = t ? (uint64_t)t->prio : 0; pthread_mutex_unlock(&G); return 1; }
    case 0x0D: { pthread_mutex_lock(&G); thr_t *t = h_get((uint32_t)regs[0], O_THREAD);   // SetThreadPriority; under DM_QOS_MAP the class follows (now on the calling thread, else at the target's next SVC)
        if (t) { t->prio = (int)regs[1]; if (g_qos_map) { if (t == cur()) qos_apply(t); else atomic_store(&t->qos_pending, 1); } }
        regs[0] = t ? 0 : R_BAD_HANDLE; pthread_mutex_unlock(&G); return 1; }
    case 0x0E: { pthread_mutex_lock(&G); thr_t *t = h_get((uint32_t)regs[2], O_THREAD);
                 regs[0] = t ? 0 : R_BAD_HANDLE; regs[1] = t ? (uint64_t)(uint32_t)t->core : 0; regs[2] = t ? t->mask : 0; pthread_mutex_unlock(&G); return 1; }
    case 0x0F: {  // SetThreadCoreMask(w0, w1 ideal core, x2 mask): -2 = use the process default (ideal core 0, mask of just that core), -1 = don't care, -3 = leave the ideal core unchanged (as in the Horizon kernel); the host only keeps the bookkeeping
        // Refused as Horizon does: a mask outside the process's cores or a core that is none of 0-3, -1, -3 (InvalidCoreId); an empty mask or one without its ideal core (InvalidCombination)
        pthread_mutex_lock(&G);
        thr_t *t = h_get((uint32_t)regs[0], O_THREAD); int c = (int)regs[1]; uint64_t m = regs[2]; int64_t r = 0;
        if (c == -2) { c = 0; m = 1; }
        if (!t) r = R_BAD_HANDLE;
        else if (m & ~PROC_CORES) r = R_BAD_CORE;
        else if (!m) r = R_BAD_COMBO;
        else if (c > 3 || c < -3) r = R_BAD_CORE;
        else if (c >= 0 && !(m >> c & 1)) r = R_BAD_COMBO;
        else { if (c >= 0) t->core = c; t->mask = m;
            // The ideal core is not in the new mask (-2/-3 keep the ideal core but pin the thread to other cores): as in Horizon, move the ideal core to the lowest core in the mask.
            // Otherwise GetCurrentProcessorNumber reports core 0 even for threads pinned to cores 1 / 2, and a job system with per-core queues (SMBW's BaseProcExecutor) takes core 0's work while nobody drains the queues of cores 1 / 2
            if (t->core < 0 || !(t->mask >> t->core & 1)) t->core = __builtin_ctzll(t->mask); }
        pthread_mutex_unlock(&G);
        regs[0] = (uint64_t)r; return 1;
    }
    case 0x10: { thr_t *t = cur(); int c = t->core;   // The current core number is always 0..2 (never negative); a thread with no ideal core reports the lowest core its mask allows, not core 0 outside it
                 regs[0] = (uint64_t)(uint32_t)(c >= 0 ? c : t->mask ? __builtin_ctzll(t->mask) : 0); return 1; }
    case 0x32: {  // SetThreadActivity(w0 thread, w1 0 runnable / 1 paused): see "Pausing threads" above
        thr_t *me = cur(); int act = (int)regs[1];
        pthread_mutex_lock(&G);
        thr_t *t = h_get((uint32_t)regs[0], O_THREAD); int64_t r = 0;
        if (!t) r = R_BAD_HANDLE;
        else if (t == me || !t->started || t->exited) r = R_BAD_STATE;   // Horizon: only a runnable or waiting thread
        else if (act == 1) {
            atomic_store(&t->pause_req, 1);
            t->world = 0;   // the game's own pause takes the thread over from a stop of all threads under way (dm_guest_stop_all), whose end then leaves it paused
            main_handoff_notify(t);   // paused peer is no longer runnable for same-core handoff waiters
            int st = atomic_fetch_or(&t->svc_state, 2);
            // the flag is set from what holds now, not left as an earlier pause had it. An SVC's exit clears it only on its slow path
            // (thr_svc_leave), so after "paused inside an SVC, resumed before the SVC ended" it stayed 1 and the next pause took a running thread for a stopped one.
            // ctx_ok: still held in the pause signal's handler (a stop of all threads that is ending, or one that just handed the thread over)
            t->paused = (st & 1) || t->ctx_ok || (t->native_wait > 0 && t->nat_ctx_ok);   // a native wait with an exact (big-stack) context counts as paused
            uint64_t t0 = now_ns(); int warned = 0;
            t->pins++;
            while (!t->paused && !t->exited) {
                pthread_kill(t->pt, SIGUSR2);   // holding G: a thread not yet exited under G is still there to signal (as dm_guest_stop_all)
                struct timespec dl; clock_gettime(CLOCK_REALTIME, &dl); dl.tv_nsec += 100000; if (dl.tv_nsec >= 1000000000) { dl.tv_sec++; dl.tv_nsec -= 1000000000; }
                pthread_cond_timedwait(&t->pcv, &G, &dl);
                if (!warned && now_ns() - t0 > 1000000000ull) { warned = 1; LOG("[RED] thread %#x still not suspended after more than 1 second (stuck in host code?)", t->handle); }
            }
            if (!--t->pins && t->closed && t->exited) thr_free(t);
        } else { atomic_store(&t->pause_req, 0); atomic_fetch_and(&t->svc_state, ~2); if (!t->ctx_ok) t->paused = 0; pthread_cond_broadcast(&t->pcv); }   // clear paused for SVC/native-wait threads on resume
        pthread_mutex_unlock(&G);
        { static int n; if (n++ < 4) LOG("SetThreadActivity %#x → %s (%s)", (uint32_t)regs[0], act ? "pause" : "resume", r ? "failed" : "ok"); }
        regs[0] = (uint64_t)r; return 1;
    }
    case 0x33: {  // GetThreadContext3(x0 out ThreadContext*, w1 thread): only for stopped threads
        pthread_mutex_lock(&G);
        thr_t *t = h_get((uint32_t)regs[1], O_THREAD); int64_t r = 0;
        if (!t) r = R_BAD_HANDLE;
        else if (!t->paused || !t->started || t->exited) r = R_BAD_STATE;
        else ctx_fill(t, (hz_ctx_t *)regs[0]);
        pthread_mutex_unlock(&G);
        regs[0] = (uint64_t)r; return 1;
    }
    case 0x25: { pthread_mutex_lock(&G); thr_t *t = h_get((uint32_t)regs[1], O_THREAD); regs[0] = t ? 0 : R_BAD_HANDLE; regs[1] = t ? t->id : 0; pthread_mutex_unlock(&G); return 1; }

    case 0x1A: {  // ArbitrateLock(w0 owner handle, x1 address, w2 this thread's tag)
        thr_t *t = cur(); uint64_t addr = regs[1];
        uint64_t spin = peanuts_lock_spin_ns(); int ls = lock_spin_stats(spin);   // PN_LOCK_SPIN (issue #392)
        if (ls) { atomic_fetch_add(&g_ls[LS_CALLS], 1); lock_spin_report(now_ns()); }
        if (lock_spin(t, (uint32_t)regs[0], addr, spin)) { regs[0] = 0; return 1; }   // the spin ended with the word changed: the SDK retries

        pthread_mutex_lock(&G);
        int64_t r = 0;
        if (ld32(addr) == ((uint32_t)regs[0] | WAITERS_BIT)) { t->waddr = addr; t->wtag = (uint32_t)regs[2];
            if (ls) atomic_fetch_add(&g_ls[LS_SLEPT], 1);   // PN_LOCK_SPIN's counters
            // Under DM_QOS_MAP the owner runs at least at this thread's class until the lock is handed over (the Horizon kernel lends the waiter's priority the same way): a user-interactive
            // waiter is never held up by a utility-class owner on a slow core
            thr_t *o = g_qos_map ? h_peek((uint32_t)regs[0], O_THREAD) : NULL;
            void *ov = o && o->pt && !o->exited && t->qos > o->qos ? plat_qos_override_start(o->pt, (plat_qos_t)t->qos) : NULL;
            r = block(t, 1, -1);
            if (ov) plat_qos_override_end(ov); }
        pthread_mutex_unlock(&G);
        regs[0] = (uint64_t)r; return 1;
    }
    case 0x1B: pthread_mutex_lock(&G); lock_handoff(regs[0]); pthread_mutex_unlock(&G); regs[0] = 0; return 1;
    case 0x1C: {  // WaitProcessWideKeyAtomic(x0 lock address, x1 condition key, w2 tag, x3 timeout)
        thr_t *t = cur(); uint64_t addr = regs[0], key = regs[1];
        pthread_mutex_lock(&G);
        // The order matters: first set the condition key = 1, then release the mutex. The SDK's InternalConditionVariable::Signal first reads the condition key in user mode, and does not issue svc 0x1D if it is 0;
        // grabbing the mutex in user mode does not go through G either. It used to do lock_handoff first and set the key after: after the release and before the key was set, another thread could grab the lock in user mode, change the condition, read key 0 and not wake anyone,
        // and this thread would then link itself in and wait forever (under parallel load the resource table read-write lock main+0x320e5e0 deadlocked: reader count 0, lock free, writer condition key 1, writer still waiting).
        // Linking into the wait chain happens inside block, still holding G: svc 0x1D has to take G, so it cannot land before this
#ifdef DM_TEST_HOOKS
#define CV_TEST_HOOK() { extern void (*dm_test_cv_after_release)(void); if (dm_test_cv_after_release) dm_test_cv_after_release(); }   // Unit test: right after releasing the lock, before linking into the wait chain
#else
#define CV_TEST_HOOK()
#endif
#ifndef DM_TEST_CV_OLD_ORDER
        st32(key, 1);
        t->wkey = key; t->waddr = addr; t->wtag = (uint32_t)regs[2];
        lock_handoff(addr); CV_TEST_HOOK();
#else   // Negative control for the unit test t_condvar only: restores the pre-fix order "release the lock first, set the key after"
        lock_handoff(addr); CV_TEST_HOOK();
        st32(key, 1);
        t->wkey = key; t->waddr = addr; t->wtag = (uint32_t)regs[2];
#endif
        int64_t r = block(t, 2, poll_wait_begin((int64_t)regs[3]));   // Timeout: the lock is not re-acquired (user mode takes it itself)
        pthread_mutex_unlock(&G);
        poll_wait_end((int64_t)regs[3], r);
        regs[0] = (uint64_t)r; return 1;
    }
    case 0x1D: {  // SignalProcessWideKey(x0 condition key, w1 count, <=0 all)
        uint64_t key = regs[0]; int cnt = (int)regs[1], n = 0;
        pthread_mutex_lock(&G);
        for (thr_t *w; (cnt <= 0 || n < cnt) && (w = pick(2, key)); n++) lock_acquire_for(w, w->waddr, w->wtag);   // In kernel order; once turned into a lock wait or woken it is no longer kind 2
        int left = 0; for (thr_t *w = g_wait; w; w = w->next) if (w->wkind == 2 && w->wkey == key) { left = 1; break; }
        if (!left) st32(key, 0);
        pthread_mutex_unlock(&G);
        regs[0] = 0; return 1;
    }

    case 0x34: {  // WaitForAddress(x0 address, w1 type, x2 value, x3 timeout): 0 wait if less than, 1 decrement if less than then wait, 2 wait if equal, 3 wait if the 64-bit value is equal
        // (Horizon 18; SDK 19's nn::os::WaitForAddress(const long*, long) uses it, which before fell into the 32-bit less-than test)
        thr_t *t = cur(); uint64_t addr = regs[0]; int type = (int)regs[1]; int32_t val = (int32_t)regs[2];
        pthread_mutex_lock(&G);
        int64_t r; uint32_t v = ld32(addr);
        int ok = type == 3 ? ld64(addr) == regs[2] : type == 2 ? (int32_t)v == val : (int32_t)v < val;
        if (ok && type == 1) { while (!cas32(addr, &v, v - 1)) if (!((int32_t)v < val)) { ok = 0; break; } }
        if (!ok) r = R_BAD_STATE;
        else { t->waddr = addr; r = block(t, 3, poll_wait_begin((int64_t)regs[3])); }
        pthread_mutex_unlock(&G);
        if (ok) poll_wait_end((int64_t)regs[3], r);
        regs[0] = (uint64_t)r; return 1;
    }
    case 0x35: {  // SignalToAddress(x0 address, w1 type, w2 value, w3 count): 0 wake, 1 increment if equal and wake, 2 if equal modify the value by waiter count and wake
        uint64_t addr = regs[0]; int type = (int)regs[1]; int32_t val = (int32_t)regs[2]; int cnt = (int)regs[3];
        pthread_mutex_lock(&G);
        int nw = 0; for (thr_t *w = g_wait; w; w = w->next) if (w->wkind == 3 && w->waddr == addr) nw++;
        int64_t r = 0;
        if (type != 0) {
            int32_t nv = val + 1;
            if (type == 2) {
                // Waking all (count <= 0) with waiters subtracts 2, not 1 (mesosphere KAddressArbiter::SignalAndModifyByWaitingCountIfEqual; Ryujinx and yuzu agree).
                // It used to subtract 1: Unity's (Engage) job fences decide from this value whether jobs are done, waiters were let through early, and the particle geometry job disagreed with the main thread's counts and wrote out of bounds (indices into texture objects, writes to a null pointer).
                if (cnt <= 0) nv = nw > 0 ? val - 2 : val + 1;
                else nv = nw == 0 ? val + 1 : nw <= cnt ? val - 1 : val;
            }
            uint32_t e = (uint32_t)val;
            if (!cas32(addr, &e, (uint32_t)nv)) r = R_BAD_STATE;
        }
        if (!r) { int n = 0;
            for (thr_t *w; (cnt <= 0 || n < cnt) && (w = pick(3, addr)); n++) wake(w, 0); }
        pthread_mutex_unlock(&G);
        regs[0] = (uint64_t)r; return 1;
    }

    case 0x45: {  // CreateEvent(→w1 write end, w2 read end)
        event_t *e = calloc(1, sizeof *e); e->refs = 2;
        pthread_mutex_lock(&G); uint32_t hw = h_new(O_EVENT_W, e), hr = h_new(O_EVENT_R, e); pthread_mutex_unlock(&G);
        regs[0] = 0; regs[1] = hw; regs[2] = hr; return 1;
    }
    case 0x11: case 0x12: case 0x17: {  // SignalEvent(write end) / ClearEvent(either end) / ResetSignal(read end, error if not signaled)
        pthread_mutex_lock(&G);
        // SignalEvent accepts only the write end; ClearEvent accepts both ends; ResetSignal accepts only the read end
        uint32_t h = (uint32_t)regs[0];
        event_t *e = num == 0x11 ? h_peek(h, O_EVENT_W) : num == 0x17 ? h_peek(h, O_EVENT_R)
                   : (h_peek(h, O_EVENT_W) ? h_peek(h, O_EVENT_W) : h_peek(h, O_EVENT_R));
        int64_t r = 0;
        if (!e) { r = (num == 0x17 && h_peek(h, O_THREAD)) ? R_BAD_STATE : R_BAD_HANDLE;
                  if (r == R_BAD_HANDLE) LOG("event SVC %#x invalid handle %#x", num, h); }
        else if (num == 0x11) { e->signaled = 1; wake_sync_waiters(e); }
        else if (num == 0x17 && !e->signaled) r = R_BAD_STATE;
        else e->signaled = 0;
        pthread_mutex_unlock(&G);
        regs[0] = (uint64_t)r; return 1;
    }
    case 0x18: {  // WaitSynchronization(→w1 index; x1 handle array, w2 count, x3 timeout)
        thr_t *t = cur(); const uint32_t *hs = (const uint32_t *)regs[1]; int n = (int)regs[2]; int64_t ns = poll_wait_begin((int64_t)regs[3]);
        int64_t deadline = ns > 0 ? (dm_detclock_enabled() ? (int64_t)guest_ns() : now_mono_ns()) + ns : 0;
        pthread_mutex_lock(&G);
        int64_t r; int idx = -1;
        for (;;) {
            if (t->cancel) { t->cancel = 0; r = R_CANCELLED; break; }
            int bad = 0;
            for (int i = 0; i < n && idx < 0; i++) if (sig_obj(hs[i], &bad)) idx = i;
            if (bad) { r = R_BAD_HANDLE; break; }
            if (idx >= 0) { r = 0; break; }
            int64_t left = ns < 0 ? -1 : ns == 0 ? 0 : deadline - (dm_detclock_enabled() ? (int64_t)guest_ns() : now_mono_ns());
            if (ns > 0 && left <= 0) { r = R_TIMEOUT; break; }
            t->whs = hs; t->whn = n; int64_t br = block(t, 4, left); t->whs = NULL; t->whn = 0;
            if (br == R_TIMEOUT) { r = R_TIMEOUT; break; }
            if (br >= 0) { idx = (int)br; r = 0; break; }   // the signalled index; -1 rechecks cancellation
        }
        pthread_mutex_unlock(&G);
        poll_wait_end((int64_t)regs[3], r);
        regs[0] = (uint64_t)r; regs[1] = idx >= 0 ? (uint64_t)idx : 0; return 1;
    }
    case 0x19: {  // CancelSynchronization(w0 thread)
        pthread_mutex_lock(&G);
        thr_t *t = h_get((uint32_t)regs[0], O_THREAD);
        if (t) { t->cancel = 1; if (t->wkind == 4) wake(t, -1); }
        pthread_mutex_unlock(&G);
        regs[0] = t ? 0 : R_BAD_HANDLE; return 1;
    }
    case 0x16: {  // CloseHandle(w0): an event is freed only when both ends are closed; after a thread handle is closed the slot is recycled, and the object is freed once the thread has also exited
        pthread_mutex_lock(&G);
        unsigned i = (uint32_t)regs[0] - 0x1000;
        if (i > 0 && i < MAX_H && (g_h[i].type == O_EVENT_R || g_h[i].type == O_EVENT_W)) {
            if (g_h[i].type == O_EVENT_W) se_unbind((uint32_t)regs[0]);
            event_t *e = g_h[i].obj; if (--e->refs == 0) free(e);
            g_h[i].type = O_FREE; g_h[i].obj = NULL;
        } else if (i > 0 && i < MAX_H && g_h[i].type == O_THREAD) {
            thr_t *t = g_h[i].obj;
            g_h[i].type = O_FREE; g_h[i].obj = NULL;
            t->closed = 1;
            if (t->exited) { if (!t->pins) thr_free(t); }
            else if (!t->started) { t->exited = 1; pthread_cond_signal(&t->cv); }   // never started: its pthread frees it (thread_main)
        }
        pthread_mutex_unlock(&G);
        regs[0] = 0; return 1;
    }
    }
    return 0;
}

// ---------- SystemEvent of the service layer ----------
// Real device: the service hands the read end of a kernel event to the client, and the guest waits on it through SDK nn::os. Host: on a guest thread, call the SDK's own
// CreateSystemEvent(inter-process=true), and the SDK creates the kernel event through SVC 0x45; the write-end handle is recorded, after which any thread (including the host audio thread) can signal it.
// The binding table (g_se) sits with the handle table at the top: CloseHandle unbinds through it
void hle_bind_system_event(void *ev, int autoclear) {      // Must be called on a guest thread (it has to execute SDK code)
    pthread_mutex_lock(&g_se_lock); uint32_t wh = se_find(ev); pthread_mutex_unlock(&g_se_lock);
    if (wh) return;
    if (!pthread_getspecific(g_keythr)) die("hle_bind_system_event must be called on a guest thread");
    static uint32_t (*create)(void *, int, int); static uint32_t (*getw)(const void *);
    if (!create) { create = guest_sym("_ZN2nn2os17CreateSystemEventEPNS0_15SystemEventTypeENS0_14EventClearModeEb");
                   getw = guest_sym("_ZN2nn2os30GetWritableHandleOfSystemEventEPKNS0_15SystemEventTypeE"); }
    uint32_t r = create(ev, autoclear, 1);
    if (r) die("CreateSystemEvent failed %#x", r);
    wh = getw(ev);
    pthread_mutex_lock(&g_se_lock);
    if (g_nse >= (int)(sizeof g_se / sizeof g_se[0])) die("SystemEvent binding table full");
    g_se[g_nse].ev = ev; g_se[g_nse].wh = wh; g_se[g_nse++].id = g_next_se_id++;
    pthread_mutex_unlock(&g_se_lock);
}
uint32_t hle_dup_readable_handle(uint32_t h) {   // A second read end of the same kernel event, as a service's handle copied to its client: each end closes on its own (refs); 0 if h is no read end
    pthread_mutex_lock(&G);
    event_t *e = h_get(h, O_EVENT_R); uint32_t r = 0;
    if (e) { e->refs++; r = h_new(O_EVENT_R, e); }
    pthread_mutex_unlock(&G);
    return r;
}
uint32_t hle_new_event(uint32_t *write_end) {   // A new kernel event, as svcCreateEvent makes it, for a host service to copy to its client: its read end; its write end in *write_end, or none when NULL
    event_t *e = calloc(1, sizeof *e); if (!e) die("event calloc");
    e->refs = write_end ? 2 : 1;
    pthread_mutex_lock(&G); uint32_t r = h_new(O_EVENT_R, e); if (write_end) *write_end = h_new(O_EVENT_W, e); pthread_mutex_unlock(&G);
    return r;
}
// a host service's event (hle_new_event's write end), signaled from a host thread (the audio renderer service's 5 ms event, hle_audren_svc.c); 0 once the handle is closed
int hle_signal_event_handle(uint32_t write_end) {
    pthread_mutex_lock(&G);
    event_t *e = h_peek(write_end, O_EVENT_W);   // a closed handle is the service's normal end, not an error
    if (e) { e->signaled = 1; wake_sync_waiters(e); }
    pthread_mutex_unlock(&G);
    return e != NULL;
}
uint64_t hle_system_event_binding(void *ev) {
    uint64_t id = 0;
    pthread_mutex_lock(&g_se_lock);
    for (int i = 0; i < g_nse; i++) if (g_se[i].ev == ev) { id = g_se[i].id; break; }
    pthread_mutex_unlock(&g_se_lock);
    return id;
}
int hle_signal_system_event_binding(uint64_t binding) {
    // Match the lifetime and signal under G, just as CloseHandle removes it under
    // G: a stale producer cannot signal a new event that reuses either number.
    pthread_mutex_lock(&G);
    uint32_t wh = 0;
    pthread_mutex_lock(&g_se_lock);
    for (int i = 0; i < g_nse; i++) if (g_se[i].id == binding) { wh = g_se[i].wh; break; }
    pthread_mutex_unlock(&g_se_lock);
    event_t *e = wh ? h_get(wh, O_EVENT_W) : NULL;
    if (e) { e->signaled = 1; wake_sync_waiters(e); }
    pthread_mutex_unlock(&G);
    return e != NULL;
}
void hle_signal_system_event(void *ev) {   // An unbound one is bound on the spot as manual-clear (only on a guest thread: off one it is skipped)
    // Lookup and signal under one hold of G: CloseHandle (which unbinds) also runs under G, so the handle cannot be closed and its number reused in between
    for (int bound = 0; ; bound = 1) {
        pthread_mutex_lock(&G);
        pthread_mutex_lock(&g_se_lock); uint32_t wh = se_find(ev); pthread_mutex_unlock(&g_se_lock);
        if (wh) {
            event_t *e = h_get(wh, O_EVENT_W);
            if (!e) die("SystemEvent write-end handle invalid %#x", wh);
            e->signaled = 1; wake_sync_waiters(e);
            pthread_mutex_unlock(&G);
            return;
        }
        pthread_mutex_unlock(&G);
        if (bound) die("SystemEvent %p still not found after binding", ev);
        // A host thread (audio, vsync) signalling an event the game has destroyed: binding needs SDK code, which only a guest thread can run, and the event is gone anyway
        // (MacNativeGames dab728a: skipped, not fatal)
        if (!pthread_getspecific(g_keythr)) { static _Atomic int once; if (!atomic_exchange(&once, 1)) LOG("[RED] SystemEvent %p signalled off a guest thread after the game destroyed it: skipped", ev); return; }
        hle_bind_system_event(ev, 0);   // guest code (SVCs take G): outside the lock
    }
}
// Signal only a bound one, from any thread; 0 when it is not bound (never bound, or the game destroyed it). For state changes the front end reports (hle_hid.c: a controller
// connected or removed), where binding on the spot is impossible off a guest thread and a destroyed event must not be bound again
int hle_signal_bound_system_event(void *ev) {
    pthread_mutex_lock(&G);
    pthread_mutex_lock(&g_se_lock); uint32_t wh = se_find(ev); pthread_mutex_unlock(&g_se_lock);
    event_t *e = wh ? h_get(wh, O_EVENT_W) : NULL;
    if (e) { e->signaled = 1; wake_sync_waiters(e); }
    pthread_mutex_unlock(&G);
    return e != NULL;
}
void hle_clear_system_event(void *ev) {   // Clear a bound service-layer SystemEvent (any thread), as the service does when its condition ends; an unbound one has nothing to clear
    pthread_mutex_lock(&G);
    pthread_mutex_lock(&g_se_lock); uint32_t wh = se_find(ev); pthread_mutex_unlock(&g_se_lock);
    if (wh) {
        event_t *e = h_get(wh, O_EVENT_W);
        if (!e) die("SystemEvent write-end handle invalid %#x", wh);
        e->signaled = 0;
    }
    pthread_mutex_unlock(&G);
}
