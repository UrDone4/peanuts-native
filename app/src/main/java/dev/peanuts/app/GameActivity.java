package dev.peanuts.app;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.pm.ActivityInfo;
import android.content.res.Configuration;
import android.graphics.Color;
import android.graphics.Typeface;
import android.hardware.input.InputManager;
import android.media.AudioAttributes;
import android.media.AudioDeviceCallback;
import android.media.AudioDeviceInfo;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.system.ErrnoException;
import android.system.Os;
import android.view.Display;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
// (the startup shader progress has its own view now, dev.peanuts.ui.PrepareCover: no ProgressBar here)
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.Date;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * Runs one game in this process (":game"): sets up its folders and environment, starts nxhost_main, and shows a SurfaceView (handed to the host's Vulkan replay with
 * nxhost_set_window) with the newest log lines and the on-screen controls (TouchControls) over it. Gamepad keys and axes, touches, the Activity lifecycle, audio focus and audio route changes go to the host through
 * Native (libnxlaunch.so → libnxhost.so's C interface); all of it reaches the host instance of this process. Leaving ends the process: the host starts once per process.
 */
public final class GameActivity extends Activity implements SurfaceHolder.Callback, InputManager.InputDeviceListener {
    private static final int KEEP_LOGS = 10;
    private static volatile GameActivity activeInstance;   // the game's screen, for oe::ExecuteProgram (executeProgram)
    private static final java.util.concurrent.atomic.AtomicInteger execSeq = new java.util.concurrent.atomic.AtomicInteger();

    private TextView overlay;
    private TextView tag, fps;   // the build tag (top left) and the frame rate with the other items (top right, Overlay) as views over the game, shown only while the host's present does not draw them (fpsTick)
    private Overlay stats;
    private final dev.peanuts.display.RunningDisplayMode runningDisplayMode = new dev.peanuts.display.RunningDisplayMode();   // running-cap platform mitigation
    private Overlay.Block tagBlock, fpsBlock;   // the build tag and the items as pixels for the host's present (fpsTick)
    private String fpsShown;   // the text the top-right view has (Overlay.key): set again only when it changes
    private static Boolean overlayEnv;   // DM_OVERLAY in env.txt: overrides the setting for this run (static: a screen created again keeps it)
    private TouchControls controls;
    private SurfaceView gameSurface;   // its last frame is kept when the game pauses (GameCapture.keepFrame)
    private SidePanel panel;
    private final HashSet<Integer> pads = new HashSet<>();   // the gamepads with a player: the on-screen controls hide while there is one
    private PadOrder order;   // which gamepad gets a player, and which is player 1 (hostSetup)
    // The in-game panel with a controller (PadPanel): the open / close combination; the pad keys the host holds down (released when the panel opens: releaseGameInput),
    // and the keys the panel took a press of (their release is the panel's too, also after it closed)
    private PadPanel.Combo combo = new PadPanel.Combo(PadPanel.OPEN_BOTH);
    private final HashMap<Integer, HashSet<Integer>> gameKeys = new HashMap<>();
    private final HashSet<Integer> panelKeys = new HashSet<>();
    private final Runnable comboHeld = () -> { if (panel != null && combo.fire(android.os.SystemClock.uptimeMillis())) InGamePanel.toggle(this, true); };   // − and + held open the game menu (InGamePanel)
    private File log;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private PadMotion padMotion;   // a gamepad's own gyroscope and accelerometer as its player's six-axis sensor (PadMotion), the phone's own sensors stay the host's
    private volatile Rumble rumble;   // the game's vibration on the controller's or the phone's vibrator
    private boolean input, started;
    private InputManager inputManager;
    private UsbPad usbPads;   // wired Xbox 360 kind of controllers Android makes no gamepad of (UsbPad)
    private AudioManager audio;
    private AudioFocusRequest focus;
    private final AudioFocus focusState = new AudioFocus();
    private boolean requestFocus() { boolean g = audio.requestAudioFocus(focus) == AudioManager.AUDIOFOCUS_REQUEST_GRANTED; focusState.requested(g); return g; }
    private AudioManager.OnModeChangedListener audioMode;   // Play with other apps' sound: no focus, a phone call interrupts the sound through the audio mode (AudioFocus.interrupts)
    private volatile AudioDeviceCallback route;
    private boolean routeReady;

    private dev.peanuts.ui.GameControls.Host controlsHost;   // this screen's controls (GameControls.clear)
    private android.content.BroadcastReceiver peanutsCtl;   // the adb control's live game commands (dev.peanuts.ctl.GameLink)
    private final dev.peanuts.display.RotationWatch rotationWatch = new dev.peanuts.display.RotationWatch(this, ui, Native::motionRotation);   // the display rotation the host maps the phone's motion sensors with, every turn (#811)

    @Override protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        activeInstance = this;
        dev.peanuts.ui.GameControls.host(controlsHost = peanutsControls());   // the stats page's console mode and frame rate cap pop-ups
        peanutsCtl = dev.peanuts.ctl.GameLink.register(this);   // the same controls for the adb control's game command, from the launcher's process
        fitOrientation();
        // the game stays behind the lock screen (GitHub issue #198: after the lid closed it was drawn over the lock screen, which then had no way to the PIN
        // prompt). Only a control command asks for it (--ez show_when_locked true, as Ondevice's), for test runs on a phone that locks
        boolean onLock = getIntent().getBooleanExtra("show_when_locked", false);
        setShowWhenLocked(onLock);
        setTurnScreenOn(onLock);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        // This game's own host (libnxhost_<title ID>.so, with its profile compiled in): a game this APK has no profile for gets a sentence, not a crash
        String id = String.valueOf(getIntent().getStringExtra("title_id"));
        // The run's exit record and the uncaught-exception handler (ExitWatch): first, so even a failure below reaches the launcher's notice. A new record only for a new run
        ExitWatch.game(this, id, getIntent().getStringExtra("name"), saved == null && !hostRunning);
        try {
            Native.load(id);
        } catch (IllegalStateException e) {
            setContentView(new FrameLayout(this));
            fail(e.getMessage());
            return;
        }
        FrameLayout root = new FrameLayout(this);
        rootView = root;
        SurfaceView surface = new SurfaceView(this);
        gameSurface = surface;
        surface.getHolder().addCallback(this);
        root.addView(surface);
        // The log's last lines (tail()): bottom left, one block only as high as its text, so it stays clear of the build tag in the corner above
        overlay = overlayText(Gravity.BOTTOM | Gravity.START, 1f);
        root.addView(overlay, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM | Gravity.START));
        // The on-screen controls take every touch and pass it to the host, which tells controls from touchscreen fingers
        controls = new TouchControls(this, Native.hasInput());
        controls.setGame(titleId());   // a layout of its own where the game has one (GameLayouts)
        root.addView(controls, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
        dev.peanuts.companion.CompanionBeside.attach(this, root, surface, controls);   // the companion beside the game on one screen, with a controller (#1013)
        // The build tag: an overlay item, on by default (fpsTick follows the switches); bold, flush in the top-left corner
        tag = overlayText(Gravity.TOP | Gravity.START, 1f);
        tag.setText(dev.peanuts.update.Shown.version(Prefs.buildTag(this)));
        tag.setTypeface(Typeface.DEFAULT_BOLD);
        tag.setVisibility(overlayOn() && dev.peanuts.overlay.Hud.tagOn(this) ? View.VISIBLE : View.GONE);   // Hud.tagOn (off by default under the pill)
        root.addView(tag, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.TOP | Gravity.START));
        // The log block may grow at most up to the tag's bottom edge (its top margin), so a long log never runs under the tag
        tag.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
            FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) overlay.getLayoutParams();
            int top = b + ((FrameLayout.LayoutParams) tag.getLayoutParams()).topMargin;
            if (lp.topMargin != top) { lp.topMargin = top; overlay.post(overlay::requestLayout); }
        });
        fps = overlayText(Gravity.TOP | Gravity.END, 0.85f);
        root.addView(fps, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.TOP | Gravity.END));
        // The same two blocks for the host's present, which draws them into the game's images (Overlay.Block): the views show only when it does not
        TextView tagPic = overlayText(Gravity.TOP | Gravity.START, 1f);
        tagPic.setTypeface(Typeface.DEFAULT_BOLD);
        tagBlock = new Overlay.Block(0, tagPic);
        fpsBlock = new Overlay.Block(1, overlayText(Gravity.TOP | Gravity.END, 0.85f));
        stats = new Overlay(this);
        panel = new SidePanel(this, () -> controls);
        root.addView(panel, new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
        controls.openSettings = panel::open;
        controls.onHome = () -> InGamePanel.toggle(this, false);   // the on-screen Home: the game menu, as a controller's Home opens it
        controls.onCapture = () -> capture(null);
        combo = new PadPanel.Combo(Prefs.panelPad(this));   // Settings › Controller: in-game panel
        panel.padButtons(PadPanel.confirmBack(Prefs.padMap(this, id), 0));   // the game's own A and B, as the host maps them from this start (0, Xbox button label swap removed)
        panel.padKeysOf = device -> InGamePanel.keys(this, device);   // each controller's own A and B (its own map from the Controllers page over the game's)
        panel.onOpen = this::releaseGameInput;
        // The layout editor needs the whole screen: the panel closes, and Paused (over the controls: its first tap would continue the game) hides while it is open;
        // the game stays paused
        controls.onEditStart = () -> { panel.close(); InGamePanel.closeOne(); pausedView.setVisibility(View.GONE); };
        controls.onEditEnd = () -> { if (paused) pausedView.setVisibility(View.VISIBLE); };
        // The panel's handle: an invisible strip along the right edge, from a sixth to a half of the way down (over the HUD rather than the controls), that opens the panel
        // on a swipe in from the edge (a tap goes nowhere: a stray touch near the edge does not open it). Under gesture navigation the system's own Back swipe from that
        // edge opens it too (onBackPressed). The one-time hint (panelHint) says so; TalkBack reads it as a button
        float dp = getResources().getDisplayMetrics().density;
        View handle = new View(this);
        float[] downX = {-1};
        handle.setOnTouchListener((v, e) -> {
            int a = e.getActionMasked();
            if (a == MotionEvent.ACTION_DOWN) downX[0] = e.getRawX();
            else if (a == MotionEvent.ACTION_MOVE && downX[0] >= 0 && downX[0] - e.getRawX() > 24 * dp) { downX[0] = -1; panel.open(); }
            else if (a == MotionEvent.ACTION_UP || a == MotionEvent.ACTION_CANCEL) downX[0] = -1;
            return true;
        });
        handle.setContentDescription("Open the in-game panel");
        handle.setOnClickListener(v -> panel.open());   // TalkBack's double tap
        root.addView(handle, root.indexOfChild(panel), new FrameLayout.LayoutParams(Math.round(20 * dp), Math.round(140 * dp), Gravity.END | Gravity.TOP));
        // Auto with a gamepad connected, or Off: the handle goes with the controls (Back or a gamepad's Home button opens the panel)
        controls.onSwitch = v -> handle.setVisibility(v ? View.VISIBLE : View.GONE);
        controls.setMode(TouchControls.mode(this, titleId()));   // the game's own Show when it has one
        root.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> handle.setTranslationY((b - t) * 0.3f - 70 * dp));
        InGamePanel.attach(this, root, panel);   // the game menu at the left (dev.peanuts.ingame.GameMenu) and its swipe in from the left edge
        // Paused (pause(): the in-game panel's Pause, or the screen coming back with pause-on-return on): the game is suspended until a tap, or A / Start on a gamepad.
        // Under the panel and its handle, so Stop stays reachable
        pausedView = new TextView(this);
        pausedView.setText("Paused\n\nTap to continue  (A or Start on a gamepad)");
        pausedView.setTextColor(Color.WHITE);
        pausedView.setTextSize(22);
        pausedView.setGravity(Gravity.CENTER);
        pausedView.setBackgroundColor(0x99000000);
        pausedView.setVisibility(View.GONE);
        pausedView.setOnClickListener(v -> unpause());
        root.addView(pausedView, root.indexOfChild(handle), new FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
        panelHint(root);
        dev.peanuts.build.ShaderCapture.cover(this, root);   // internal shader preparation stays behind a progress screen
        root.setOnApplyWindowInsetsListener((v, in) -> { insetOverlay(in); return in; });   // again whenever the insets change (a turn, a fold)
        setContentView(root);
        dev.peanuts.screens.TvPicture.fit(this);   // on a TV or monitor, a picture of at most 1080 lines and the TV's game mode (#358)
        immersive();
        if (!dev.peanuts.build.ShaderCapture.active(this)) {   // preparation is not a play session
            dev.peanuts.companion.Companion.start(this, getIntent().getStringExtra("name"));   // the companion on the second display
            dev.peanuts.launch.RecentGames.touch(this, getIntent().getStringExtra("peanuts_list_id") != null ? getIntent().getStringExtra("peanuts_list_id") : id, getIntent().getStringExtra("name"));   // last-3-played dynamic shortcuts (LAUNCHERS.md), by the title ID the list holds (an edition's start: MainActivity.start)
        }
        TextInput.screen(this);
        CtrlScreen.screen(this);   // the controller applet's join screen shows on this screen (again, when the game was waiting on it as the screen was recreated)
        UserPicker.screen(this);   // the user selector shows on this screen, as the input box   // the keyboard applet's input box shows on this screen (again, when the game was waiting on it as the screen was recreated)
        // The host starts once per process. A screen created again while it runs (Android recreated the activity: "Don't keep activities", a font or language
        // change while in the background) takes its window over; a screen restored into a new process (Android ended the old one while it was in the background)
        // has no game to show: the game was stopped, and the user starts it again
        if (hostRunning) attach();
        else if (saved == null) start();
        else {
            String why = ExitWatch.restoredCause(this);   // what Android said about the end, told here once (the launcher does not tell it again)
            fail("The game was stopped while it was in the background (Android ended its process)." + (why != null ? " " + why : "") + " Unsaved progress is lost; start it again from the launcher.");
        }
    }

    /** The overlay's text (build tag, stats, log lines): all one small size, 8 sp (at 11-12 sp they covered the touch buttons games put in the corners), white with a
     *  shadow on a faint dark pill with tight padding, so it reads over any scene; touches pass through to the controls */
    static final int OVERLAY_SP = 8;
    private TextView overlayText(int gravity, float alpha) {
        TextView t = new TextView(this);
        float dp = getResources().getDisplayMetrics().density;
        t.setTextColor(Color.WHITE);
        t.setShadowLayer(2, 0, 0, Color.BLACK);
        t.setTextSize(OVERLAY_SP);
        t.setGravity(gravity);
        t.setAlpha(alpha);
        t.setPadding(Math.round(3 * dp), Math.round(1 * dp), Math.round(3 * dp), Math.round(1 * dp));
        android.graphics.drawable.GradientDrawable bg = new android.graphics.drawable.GradientDrawable();
        bg.setColor(0x80000000);
        bg.setCornerRadius(3 * dp);
        t.setBackground(bg);
        t.setClickable(false);
        t.setFocusable(false);
        return t;
    }

    /**
     * The overlay stays clear of the window's rounded corners and the display cutout (issue #105: the window is edge to edge, so a corner cut the top-right items in half).
     * From the window's insets, per corner, whatever the display: RoundedCorner's radius (null where the window does not reach a corner), and the cutout's safe insets
     * (OverlayInset). The views get it as margins, the blocks the host draws as transparent margin in their bitmaps (Overlay.Block.inset)
     */
    private void insetOverlay(android.view.WindowInsets in) {
        android.view.RoundedCorner tl = in.getRoundedCorner(android.view.RoundedCorner.POSITION_TOP_LEFT), tr = in.getRoundedCorner(android.view.RoundedCorner.POSITION_TOP_RIGHT),
                bl = in.getRoundedCorner(android.view.RoundedCorner.POSITION_BOTTOM_LEFT);
        android.view.DisplayCutout cut = in.getDisplayCutout();
        int cl = cut == null ? 0 : cut.getSafeInsetLeft(), ct = cut == null ? 0 : cut.getSafeInsetTop(), cr = cut == null ? 0 : cut.getSafeInsetRight();
        int[] a = OverlayInset.topLeft(tl == null ? 0 : tl.getRadius(), cl, ct), b = OverlayInset.topRight(tr == null ? 0 : tr.getRadius(), cr, ct);
        tagBlock.inset(a[0], a[1], 0);
        fpsBlock.inset(0, b[1], b[0]);
        margins(tag, a[0], a[1], 0);
        margins(fps, 0, b[1], b[0]);
        int[] c = OverlayInset.topLeft(bl == null ? 0 : bl.getRadius(), cl, 0);   // the log block, bottom left: sideways by the corner, up by the same as a top one down
        FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) overlay.getLayoutParams();
        if (lp.leftMargin != c[0] || lp.bottomMargin != c[1]) { lp.leftMargin = c[0]; lp.bottomMargin = c[1]; overlay.requestLayout(); }
    }
    private static void margins(View v, int l, int t, int r) {
        FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) v.getLayoutParams();
        if (lp.leftMargin == l && lp.topMargin == t && lp.rightMargin == r) return;
        lp.leftMargin = l; lp.topMargin = t; lp.rightMargin = r;
        v.requestLayout();
    }

    // show the cold pipeline build while the native host waits to start the game.
    private final Runnable prewarmPoll = this::prewarmTick;
    private dev.peanuts.ui.PrepareCover prewarmCover;   // the home screen's background, the game's cover, a peanut cracking open, the count (dev.peanuts.ui.PrepareCover)

    private void prewarmTick() {
        ui.removeCallbacks(prewarmPoll);
        long progress = Native.prewarmProgress();
        dev.peanuts.companion.Companion.preparing(progress != 0);   // the second screen's start page stays up meanwhile
        if (progress == 0) {
            if (prewarmCover != null) {
                rootView.removeView(prewarmCover);
                prewarmCover = null;
            }
            return;
        }
        if (progress > 0) {
            int total = (int) (progress >>> 32), done = (int) progress;
            if (prewarmCover == null) {
                GpuDriver.Info drv = GpuDriver.selected(this, titleId());
                prewarmCover = new dev.peanuts.ui.PrepareCover(this, titleId(), getIntent().getStringExtra("name"), drv == null ? null : drv.label(),
                        Native::prewarmSkip, this::end);
                rootView.addView(prewarmCover, rootView.indexOfChild(pausedView), new FrameLayout.LayoutParams(-1, -1));
            }
            prewarmCover.set(done, total);
        }
        ui.postDelayed(prewarmPoll, 150);
    }


    private boolean overlayOn() { return overlayEnv != null ? overlayEnv : Prefs.overlay(this); }

    /**
     * Thread placement (Native.pinThreads): every 5 s, for threads the game and the replay start later; stops when the phone reports no clocks. Use fast cores
     * (Game settings) keeps it on for the whole run. Without it, it runs while Android has the game's process out of its top-app group: a tap on another app's
     * window on the other screen (the AYN Thor's launcher on Screen-2) makes that app the top one, the game's process goes to foreground (GameHold keeps it
     * there), and the Thor's scheduler kept the game's threads on the small cores, 94-97 % of their running time against 42 % as the top app; with the threads
     * placed, about half ran on the middle cores and the game needed 55 % of a core where it had needed 81 % (DAVE THE DIVER, 30 fps, 2026-11-24). Back in
     * top-app the placement is undone (Native.unpinThreads): Android's move between cpusets left the threads where they were placed
     */
    private final Runnable pinRun = this::pinTick;
    private boolean topResumed = true;
    // static, process-wide as hostInBackground: a screen recreated while the game runs (attach: a fold, a turn) knows the old screen's placement is in
    // force, and its pinStart undoes it in top-app (an instance field started false there, and the threads stayed on the fast cores)
    private static boolean pinnedAway;
    // keep the launched pack's tuning when a new Activity attaches to the same host.
    private static boolean tuneMainThread, pinnedSeparateMain;
    private void pinTick() {
        boolean asked = Prefs.pinThreads(this, titleId());
        // stopped (Home, another app full screen) the game is suspended and Android has the process in background: no placement each second for it
        // (a /proc scan of every thread on this thread); onStart starts the loop again, which undoes a placement made before the stop once the game is the top app
        if (!asked && stopped) return;
        // undo the opt-in placement when the player turns off Use fast cores.
        boolean separateMain = asked && tuneMainThread;
        if (pinnedSeparateMain && !separateMain) Native.unpinThreads();
        pinnedSeparateMain = separateMain;
        String group = asked ? null : cpuGroup();
        boolean demoted = group != null && !group.equals("top-app");
        if (!asked && demoted != pinnedAway) {
            pinnedAway = demoted;
            if (!demoted) { try { Native.unpinThreads(); } catch (UnsatisfiedLinkError ignored) {} }   // Android's move back did not give them all cores (Thor, 2026-11-24)
            android.util.Log.i("peanuts", demoted ? "not Android's top app (cpu group " + group + "): the game's threads go to the fast cores while it lasts" : "Android's top app again: thread placement ends");
        }
        if (!asked && !demoted && topResumed) return;   // the top app, and Android placed the threads back itself: the loop ends (losing the top activity starts it again)
        if ((asked || demoted) && Native.pinThreads(separateMain) < 0) return;
        ui.postDelayed(pinRun, asked ? 5000 : 1000);   // not the top activity: looked at each second (the group follows a moment after)
    }
    /** At the start and when a recreated screen attaches to the running game (attach: the old screen's loops were stopped); one loop, never two */
    private void pinStart() {
        ui.removeCallbacks(pinRun);
        if (Prefs.pinThreads(this, titleId()) || !topResumed || pinnedAway || pinnedSeparateMain) ui.postDelayed(pinRun, 2000);   // restore placement in top-app
    }
    /** This process's cgroup for the CPU ("top-app", "foreground", "background", ...) from /proc/self/cgroup; null when it cannot be read */
    static String cpuGroup() {
        try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader("/proc/self/cgroup"))) {
            for (String l; (l = r.readLine()) != null; ) { int i = l.indexOf(":cpu:/"); if (i >= 0) return l.substring(i + 6).trim(); }
        } catch (java.io.IOException | RuntimeException ignored) {}
        return null;
    }

    /**
     * A four-finger tap on the game's screen hides or shows the companion or Peanuts' page on the second display (dev.peanuts.companion.Companion.toggleScreen): four
     * fingers down within FOUR_DOWN_MS of the first, lifted within FOUR_UP_MS, none moving more than FOUR_SLOP_DP. From the fourth finger on the game gets a cancel
     * for every touch and nothing more until the last finger is up, so the gesture never reaches it as fingers (a game's own four-finger touch has to start slower)
     */
    private static final long FOUR_DOWN_MS = 350, FOUR_UP_MS = 600;
    private static final float FOUR_SLOP_DP = 40;
    private long fourFirst, fourAt;
    private boolean fourHeld, fourSpoiled;
    private final float[] fourX = new float[4], fourY = new float[4];
    private final int[] fourId = new int[4];   // by pointer ID: a finger lifted before the others shifts the later events' pointer indices
    @Override public boolean dispatchTouchEvent(MotionEvent e) {
        int act = e.getActionMasked();
        if (act == MotionEvent.ACTION_DOWN) { fourFirst = e.getEventTime(); fourHeld = false; fourSpoiled = false; }
        if (!fourHeld && act == MotionEvent.ACTION_POINTER_DOWN && e.getPointerCount() == 4 && e.getEventTime() - fourFirst <= FOUR_DOWN_MS) {
            fourHeld = true; fourAt = e.getEventTime();
            for (int i = 0; i < 4; i++) { fourId[i] = e.getPointerId(i); fourX[i] = e.getX(i); fourY[i] = e.getY(i); }
            MotionEvent cancel = MotionEvent.obtain(e);
            cancel.setAction(MotionEvent.ACTION_CANCEL);
            super.dispatchTouchEvent(cancel);   // the game lets go of the three fingers it had
            cancel.recycle();
            return true;
        }
        if (!fourHeld) return super.dispatchTouchEvent(e);
        float slop = FOUR_SLOP_DP * getResources().getDisplayMetrics().density;
        if (act == MotionEvent.ACTION_POINTER_DOWN) fourSpoiled = true;   // a fifth finger
        if (act == MotionEvent.ACTION_MOVE)
            for (int i = 0; i < 4; i++) { int k = e.findPointerIndex(fourId[i]); if (k >= 0 && Math.hypot(e.getX(k) - fourX[i], e.getY(k) - fourY[i]) > slop) fourSpoiled = true; }
        if (act == MotionEvent.ACTION_CANCEL) { fourHeld = false; return true; }
        if (act == MotionEvent.ACTION_UP) {
            fourHeld = false;
            if (!fourSpoiled && e.getEventTime() - fourAt <= FOUR_UP_MS) fourFingerTap();
        }
        return true;
    }
    private void fourFingerTap() {
        Boolean shown = dev.peanuts.companion.Companion.toggleScreen(this);
        if (shown == null) return;
        if (rootView != null) rootView.performHapticFeedback(android.view.HapticFeedbackConstants.CONFIRM);
        dev.peanuts.ui.Popups.info(this, shown ? "Second screen back. Four-finger tap to hide it." : "Second screen hidden. Four-finger tap to show it.", "second-screen");   // a pop-up over the game, not a toast
    }

    /**
     * The skipped-work notice (SkipNotice): every 5 s from 30 s after the start, ask the host whether the replay skipped a large share of the game's draws for causes of the
     * GPU driver (Native.skipStatus, DM_VK_SKIP_WARN); the host says so once, after the first loading seconds, and the notice shows once per run: small, at the bottom,
     * a tap dismisses it, it fades after 20 s. Stops after showing, or when this host cannot say (no such entry point: an empty answer every time is still polled, cheaply)
     */
    private static boolean skipShown;
    private FrameLayout rootView;
    private final Runnable skipRun = this::skipTick;
    private void skipTick() {
        if (skipShown || rootView == null) return;
        if (!stopped && !paused) {
            int pct = SkipNotice.percent(Native.skipStatus());
            if (pct > 0) { skipShown = true; skipShow(pct); return; }
        }
        ui.postDelayed(skipRun, 5000);
    }
    private void skipStart() {
        ui.removeCallbacks(skipRun);
        warmStart();   // the "Preparing graphics" notice, started and stopped with this one
        if (!skipShown) ui.postDelayed(skipRun, 30000);
    }
    private void skipShow(int pct) {
        if (dev.peanuts.smooth.Smooth.hides(this, dev.peanuts.smooth.SmoothItems.SKIP)) { Native.note("skipped work: " + pct + " % of draws; the notice is off (Smooth Experience)"); return; }
        GpuDriver.Info drv = GpuDriver.selected(this, titleId());
        String st = Native.skipStatus();
        Native.note("skipped work: notice shown (" + pct + " % of draws; driver: " + (drv == null ? "system" : drv.label()) + ")");
        TextView h = new TextView(this);
        h.setText(SkipNotice.noMesh(st) ? SkipNotice.textNoMesh(pct) : SkipNotice.text(pct, drv == null ? null : drv.label()));
        h.setTextColor(Color.WHITE);
        h.setTextSize(13);
        float dp = getResources().getDisplayMetrics().density;
        int p = Math.round(10 * dp);
        h.setPadding(p, p, p, p);
        android.graphics.drawable.GradientDrawable bg = new android.graphics.drawable.GradientDrawable();
        bg.setColor(0xCC000000);
        bg.setCornerRadius(10 * dp);
        h.setBackground(bg);
        h.setMaxWidth(Math.round(460 * dp));
        h.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        lp.bottomMargin = Math.round(24 * dp);
        rootView.addView(h, panel != null ? rootView.indexOfChild(panel) : rootView.getChildCount(), lp);
        Runnable gone = () -> h.animate().alpha(0).setDuration(600).withEndAction(() -> rootView.removeView(h)).start();
        h.setOnClickListener(v -> gone.run());
        h.postDelayed(gone, 20000);
    }

    // the "Preparing graphics" notice (dev.peanuts.ui.WarmNotice; vka_warmnote.h). Every second, ask the host how many pipelines its background threads
    // still make while draws are skipped for them (Native.warmStatus): shown, small, at the top, while that is above 0, with the count; gone when it is 0. A host without
    // the entry point (-1) is not asked again. Without it a first run looked broken: EA SPORTS FC 27's pitch was black for a minute with no word why on screen
    private TextView warmView;
    private boolean warmQuiet;   // Smooth Experience took the notice: its log line is written once a run
    private final Runnable warmRun = this::warmTick;
    private void warmStart() { ui.removeCallbacks(warmRun); ui.postDelayed(warmRun, 1000); }
    private void warmTick() {
        if (rootView == null) return;
        int n = stopped || paused ? 0 : Native.warmStatus();
        if (dev.peanuts.ui.WarmNotice.shown(n) && dev.peanuts.smooth.Smooth.hides(this, dev.peanuts.smooth.SmoothItems.WARM)) {   // Smooth Experience: the log only, once
            if (!warmQuiet) Native.note("preparing graphics: " + n + " pipelines waiting; the notice is off (Smooth Experience)");
            warmQuiet = true;
        } else if (dev.peanuts.ui.WarmNotice.shown(n)) {
            if (warmView == null) {
                warmView = new TextView(this);
                warmView.setTextColor(Color.WHITE);
                warmView.setTextSize(13);
                float dp = getResources().getDisplayMetrics().density;
                int p = Math.round(8 * dp);
                warmView.setPadding(p, p, p, p);
                android.graphics.drawable.GradientDrawable bg = new android.graphics.drawable.GradientDrawable();
                bg.setColor(0xCC000000);
                bg.setCornerRadius(10 * dp);
                warmView.setBackground(bg);
                warmView.setMaxWidth(Math.round(460 * dp));
                FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.TOP | Gravity.CENTER_HORIZONTAL);
                lp.topMargin = Math.round(16 * dp);
                rootView.addView(warmView, panel != null ? rootView.indexOfChild(panel) : rootView.getChildCount(), lp);
                Native.note("preparing graphics: notice shown (" + n + " pipelines waiting)");
            }
            warmView.setText(dev.peanuts.ui.WarmNotice.text(n));
        } else if (warmView != null) {
            rootView.removeView(warmView);
            warmView = null;
            Native.note("preparing graphics: notice hidden");
        }
        if (dev.peanuts.ui.WarmNotice.poll(n)) ui.postDelayed(warmRun, 1000);
    }


    // the active display reports the compositor's required buffer-queue lead, independent of nominal refresh.
    private void presentationDeadlineUpdate() {
        android.view.Display display = getDisplay();
        Native.presentationDeadlineSet(display == null ? 0 : display.getPresentationDeadlineNanos());
    }


    /**
     * The overlay, twice a second: top right the frame rate and the other items that are on (Overlay), top left the build tag; nothing is read while it is off. Both go to
     * the host's present, which draws them into the game's images (Overlay.Block, redrawn only when the text changed), so the window over the SurfaceView stays still; the
     * views show them only while the present does not (not yet drawn, DM_VK_OVERLAY=0, a failure), the top-right one set again only when its text changed
     */
    private void fpsTick() {
        dev.peanuts.launch.PlayTime.tick(this, titleId(), started && resumedNow && !stopped && !paused && prewarmCover == null);   // total play time (only while the game runs, not behind "Preparing shaders")
        dev.peanuts.online.OnlineBeat.tick(this, titleId(), started && resumedNow && !stopped && !paused && prewarmCover == null);   // an online start's beat to Nextendo, once a minute while it runs
        // Stable 30 uses a window-local 60 Hz mode; requested FG and the running cap are authoritative.
        if (started && resumedNow && !stopped && !paused) runningDisplayMode.update(this, Native.fpsCapStatus(), Native.frameGenEnabled(), Lsfg.target(this), Lsfg.multiplier(this));
        else runningDisplayMode.clear(this);
        if (stopped || paused) { ui.postDelayed(this::fpsTick, 2000); return; }   // nothing to show: no readings (thermal, battery, the host's counters) while suspended
        if (started && resumedNow) presentationDeadlineUpdate();   // reuse the active 500 ms tick, after the mode request
        boolean on = overlayOn() && !dev.peanuts.ui.GameScreen.hidesOverlay(this);   // && !GameScreen.hidesOverlay (the second screen's stats page is up)
        CharSequence t = on ? stats.tick() : null, g = on && dev.peanuts.overlay.Hud.tagOn(this) ? tag.getText() : null;   // Hud.tagOn (off by default under the pill)
        dev.peanuts.ui.GameScreen.buildTag(tag.getText());   // the stats page always names the build (whatever the overlay's own tag switch says)
        boolean host = tagBlock.host(g) & fpsBlock.host(t);   // both every time: a block that is off empties its corner
        fps.setVisibility(!host && t != null ? View.VISIBLE : View.GONE);
        tag.setVisibility(!host && g != null ? View.VISIBLE : View.GONE);
        if (!host && t != null) {
            String k = Overlay.key(t);
            if (!k.equals(fpsShown)) { fps.setText(t); fpsShown = k; }   // the same text again would lay the window out again for nothing
        }
        ui.postDelayed(this::fpsTick, 500);
    }

    private String saveHow = "new", saveNote;

    /**
     * The game's save folder: the one picked in Folders, else the app's own saves/&lt;id&gt; (AppStorage.save; the device save beside it). An older version's save in
     * the old default folder beside the game (&lt;Switch2 root&gt;/saves/&lt;id&gt; for the play app, saves-test/&lt;id&gt; for the test app: Prefs.oldSaveDefault) is
     * copied in once, when the app's save is empty (defaultSave, SaveMigrate). An empty folder is then filled from the private save of the first versions
     * (&lt;app files&gt;/save/&lt;id&gt;, "migrated"), else from &lt;Switch2 root&gt;/save-seed/&lt;id&gt; (seeded). Falls back to that private folder.
     */
    private File saveDir(File files, File game, String id, String cardId) throws IOException {
        File priv = new File(files, "save/" + id);
        String chosen = SavePick.picked(k -> Prefs.folder(this, k), cardId, id);   // the user's pick (Folders…): used as it is, never migrated into or seeded (the launcher asked about copying)
        // the saves folder of Settings › Library, set but out of reach (no All files access, the folder gone, or this game's folder in it gone once it
        // played from there): never the app's older save, or a new empty one, in its place
        if (testSave == null && chosen == null) { String why = AppStorage.saveFolderProblem(this, id); if (why != null) throw new IOException(why + " " + DefaultSaves.NOT_STARTED); }
        File dir = testSave != null ? new File(testSave) : chosen != null ? new File(chosen) : defaultSave(game, id);
        // A picked save folder that is gone is never made again here: that would start a new empty save in its place (the launcher asks: the app's save, or pick it again)
        if (testSave == null && chosen != null && !dir.isDirectory()) throw new IOException(GameFile.saveGoneText(dir.getName()));
        // The save's lock first (kept while the game runs), then a restore (Restore saves…) or swap stopped part way is finished (SaveStore's journal, the host's
        // rules); one that cannot be finished stops the start: never a half save
        String back = SaveBack.apply(this, dir);   // the Save timeline's way back to an earlier save, asked for just before this start
        if (back != null) dev.peanuts.ui.Toasts.makeText(this, back, Toast.LENGTH_LONG).show();
        holdLock(dir);
        try {
            if (SaveStore.recoverLocked(dir)) saveNote = "a save restore or swap that was stopped was finished first";
            { String users = UserSaveDirs.recoverUsers(dir); if (users != null) saveNote = users; }   // each user's save (UserSaveDirs; one that cannot be finished stops no start)
        } catch (IOException e) {
            throw new IOException("The save folder has an unfinished restore that cannot be finished: " + e.getMessage());
        }
        if (testSave != null) {   // a test run's own save folder (env.txt, test app only): used as it is
            if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("cannot create the test save folder " + dir);
            saveHow = "DM_SAVE from env-" + id + ".txt (test app)";
            return dir;
        }
        try {
            File root = game.getAbsoluteFile().getParentFile();
            for (String x : new String[] {".old", ".pend1", ".pend2"})   // a commit was interrupted: the host finishes it at mount (plat_swap_recover), before anything is migrated or seeded
                if (new File(dir.getPath() + x).exists()) { saveHow = "recovering"; return dir; }
            if (!dir.isDirectory() && !dir.mkdirs() || !dir.canWrite()) throw new IOException("cannot create " + dir);
            if (chosen == null) DefaultSaves.played(this, id, dir);   // a game that plays from the saves folder lives there from now on
            if (chosen != null) { saveHow = isEmpty(dir) ? "chosen, new" : "chosen"; return dir; }
            if (!isEmpty(dir)) { saveHow = "existing"; return dir; }
            if (!isEmpty(priv)) { copyTree(priv, dir); saveHow = "migrated"; return dir; }
            File seed = new File(root, "save-seed/" + id);
            if (!isEmpty(seed)) { copyTree(seed, dir); saveHow = "seeded"; return dir; }
            return dir;
        } catch (IOException | RuntimeException e) {
            // a save in the saves folder of Settings › Library (shared storage, an SD card) that cannot be made or written stops the start, as a
            // folder that is gone does: the app's private folder in its place would be another save, played without the player knowing
            String sf = dev.peanuts.PeanutsPrefs.saveDir(this);
            if (chosen == null && sf != null && !sf.isEmpty() && SaveStore.inside(dir, new File(sf)))
                throw new IOException("The save folder " + dir + " in the saves folder cannot be used (" + e.getMessage() + "). " + DefaultSaves.NOT_STARTED);
            saveNote = "save folder " + dir + " unusable (" + e.getMessage() + "), using the app's private folder";
            saveHow = isEmpty(priv) ? "new" : "existing";
            return mkdirs(priv);
        }
    }

    /**
     * The default save: the app's saves/&lt;id&gt;, after the one-time copy of the old default's save into it (SaveMigrate: checked file by file, under both saves'
     * locks, never over a save the app has, the old folder only read). When the copy fails, this start plays the old folder, as before, and says so; the next start
     * tries again. Once copied (Prefs.migratedFrom), the app's save is the game's for good. With a saves folder set in Settings › Library, "the app's save" is
     * the game's folder there (AppStorage.save), and the old save goes straight into it
     */
    private File defaultSave(File game, String id) {
        File app = AppStorage.save(this, id), old = Prefs.oldSaveDefault(game, id);
        if (Prefs.migratedFrom(this, id) != null) return app;
        SaveMigrate.Result r = SaveMigrate.migrate(old, app);
        String into = SaveStore.same(app, AppStorage.appSave(this, id)) ? "the app's storage" : "your saves folder";
        switch (r.state) {
            case COPIED:
                Prefs.migratedFrom(this, id, old.getPath());
                saveNote = "copied once from " + old + " (" + r.copied.files + " files, " + SaveStore.size(r.copied.bytes) + ", checked); that folder is kept as it was";
                dev.peanuts.ui.Toasts.makeText(this, "Your save was copied into " + into + " (" + app + "). The old folder " + old + " is kept as it was.", Toast.LENGTH_LONG).show();
                return app;
            case FAILED:
                saveNote = "not copied into " + into + " (" + r.message + "): this start plays the save in " + old + "; the next start tries again";
                dev.peanuts.ui.Toasts.makeText(this, "Your save could not be copied into " + into + " (" + r.message + "). This start plays it where it is, " + old + ".", Toast.LENGTH_LONG).show();
                return old;
            default:   // the app has a save already, or there is none to copy
                return app;
        }
    }

    private static boolean isEmpty(File d) { String[] l = d.list(); return l == null || l.length == 0; }

    // the save backed up before the first start of another app version, pack or save folder (issue #514: SaveStore.beforeNewBuild), under the save's
    // lock (saveDir took it) and before the host has the save. Where Back up saves puts its copies (the shared save-backups/<id>, else the app's own when backups
    // go out as a .zip: SaveUi.target), so Restore saves lists it. A test run's own save, and a save whose commit the host finishes at mount, get none. A backup
    // that cannot be made stops no start: a toast says so, and the next start tries again
    private void beforeNewBuild(File save, File game, String id, String saveId, File packDir) throws IOException {
        if (testSave != null || "recovering".equals(saveHow)) return;
        if (!dev.peanuts.settings.ModsSection.codeModsOn(this, id, game, packDir)) return;   // games with code mods only (owner 2026-11-26)
        File shared = Prefs.backupsDir(game, saveId), appRoot = AppStorage.root(this);
        File backups = SaveZip.export(shared, appRoot, android.os.Environment.isExternalStorageManager() && SaveZip.writable(shared)) ? SaveZip.appBackups(appRoot, saveId) : shared;
        String start = BuildConfig.VERSION_NAME + " " + BuildConfig.NX_COMMIT + "\t" + packDir.getAbsolutePath() + "\t" + save.getAbsolutePath();
        String note;
        try {
            List<SaveStore.Backup> made = SaveStore.beforeNewBuild(save, new ArrayList<>(UserSaveDirs.others(save).values()), backups,
                    new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.ROOT).format(new Date()), new File(getFilesDir(), "save-starts/" + saveId + ".txt"), start);
            if (made.isEmpty()) return;
            note = "backed up before the first start of this build: " + made.get(0).dir + (made.size() > 1 ? " and " + (made.size() - 1) + " more" : "");
        } catch (IOException | RuntimeException e) {
            String why = e.getMessage() != null ? e.getMessage() : e.toString();
            // the game's own pack while code mods are on (Play without mods): the start #514 lost saves to, so it does not go on without the copy (start's catch: fail)
            if (!dev.peanuts.build.ModdedBuild.isVariantPack(packDir))
                throw new IOException("Your save could not be backed up (" + why + "), so the game does not start without its code mods: it could write over the save you made with them. "
                        + "Back up saves on the game's Saves tab, or wait for the build with mods.");
            note = "not backed up before the first start after an update or a pack change (" + why + ")";
            dev.peanuts.ui.Toasts.makeText(this, "Your save could not be backed up before the first start after an update or a pack change: " + why, Toast.LENGTH_LONG).show();
        }
        saveNote = saveNote == null ? note : saveNote + "; " + note;
    }


    private static void copyTree(File from, File to) throws IOException {
        if (from.isDirectory()) {
            if (!to.isDirectory() && !to.mkdirs()) throw new IOException("cannot create " + to);
            File[] l = from.listFiles();
            if (l != null) for (File f : l) copyTree(f, new File(to, f.getName()));
        } else Files.copy(from.toPath(), to.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING);
    }

    // ---- The readiness check before the host starts (Readiness.java, app/README.md "Readiness check"): the Vulkan facts of the driver this game starts with, against the
    // host's needs and the game's readiness.tsv. Required items missing: a dialog names them with the GPU and driver, and the player goes back or tries anyway; degraded
    // ones: a notice the player can turn off for this phone and driver. Its one line goes into the game's log after the start ([readiness] ...) ----
    private boolean readinessDone, triedAnyway;
    /** The DM_ switches this build reads (BuildConfig.NX_ENV_SWITCHES, from peanuts-docs/reference/env_switches.tsv) */
    static final java.util.Set<String> KNOWN_SWITCHES = new java.util.HashSet<>(java.util.Arrays.asList(BuildConfig.NX_ENV_SWITCHES.split(" ")));
    private final List<String> unknownNotes = new ArrayList<>();
    private final List<String> quietNotes = new ArrayList<>();   // start lines for the log only, no toast (a default frame rate's missing variant)
    private List<String> advNotes = new ArrayList<>();   // the [adv] log lines: every override in effect and where it came from (AdvancedSettings.notes)
    private String shapeNote;   // Aspect ratio › Screen shape: the window it read and the shape passed, for the log
    private String langNote;    // the game language changed to one the game's NACP has, for the log   // #639

    /** The game's NACP SupportedLanguageFlag: a .nup's meta block (its control.nacp record), a folder dump's control data; 0 when not known */
    static int gameLanguages(String game) {
        if (game == null) return 0;
        File g = new File(game);
        try { return Nup.isNup(g) ? Nup.peek(g).gameMeta().languages : Nacp.languages(DumpLayout.controlDir(g)); }
        catch (IOException | RuntimeException e) { return 0; }
    }
    private int readinessEnv;   // the lines the readiness check ran with (readinessHold), for the log

    /** Where a user line with this key came from, for the [RED] line: the last of env.txt, the game's settings, env-<id>.txt that has it */
    private String switchFrom(String key, File files, String id) {
        String from = "env.txt";
        if (has(envLines(Prefs.gameEnv(this, id)), key)) from = "the game's settings";
        if (has(quietEnv(new File(files, "env-" + id + ".txt")), key)) from = "env-" + id + ".txt";
        return from;
    }
    private static boolean has(List<String> lines, String key) { for (String kv : lines) if (kv.substring(0, kv.indexOf('=')).trim().equals(key)) return true; return false; }

    /**
     * The environment the launcher's settings give the game, in start()'s order before the user's lines (which come after and win): Game resolution, frame generation,
     * FSR, the frame rate cap, the GPU driver, GPU timing, the button labels, the two Vulkan options and the game language. start() and the readiness check (readinessHold) both take it.
     * Returns the GPU driver's line for the log
     */
    /** The display's refresh rate in whole Hz (60, 90, 120...), 60 when it can't be read */
    private int displayHz() {
        android.view.Display d = getDisplay();
        int hz = d == null ? 60 : Math.round(d.getRefreshRate());
        return hz >= 30 && hz <= 240 ? hz : 60;
    }

    private int capDisplayHz(int maximum) {
        return Math.max(60, Math.min(maximum, Math.max(displayHz(), Prefs.displayMaxHz(getDisplay()))));   // the menus' display rule (Prefs.displayMaxHz)
    }
    /** the frame limit a stored one runs at on this game's display: a 90 or 120 above the display's highest refresh rate is kept and runs at that rate (fps cap audit B5) */
    private int onScreen(int stored) { return FrameRateCaps.onScreen(stored, Prefs.displayMaxHz(getDisplay())); }
    private int limitRate(int stored) { return FrameRateCaps.limitRate(stored, Prefs.displayMaxHz(getDisplay())); }

    // The native run survives Activity recreation (attach); keep its launch timing mode too.
    private static boolean gameOwnedAtStart;
    boolean gameOwnedAtStart() { return gameOwnedAtStart; }
    private static int fpsModeAtStart;
    // the variant this run started (Profile.fpsVariant), null for none; whether the cap asked for one the pack does not hold complete (the panel says so)
    private static String fpsVariantAtStart;
    private static boolean fpsVariantMissing;
    boolean fpsRestartRequired(int selected) {
        Profile p = Profile.of(titleId());
        return p != null ? p.fpsRestart(fpsModeAtStart, onScreen(selected)) : (selected == FrameRateCaps.GAME_OWNED) != gameOwnedAtStart;
    }
    /** The limit that holds a limited game's pick while it runs, as a stored value; null when only the next start takes it. Game owned is the next start's: until then the
     *  game is held at the rate it picks itself, not at the limit from before */
    Integer heldNow(int pick) {
        if (gameOwnedAtStart) return null;
        int v = pick == FrameRateCaps.GAME_OWNED ? FrameRateCaps.ownRate(Profile.of(titleId())) : pick;
        return fpsRestartRequired(v) ? null : v;
    }
    void holdNow(int pick) {
        Integer v = heldNow(pick);
        if (v == null) return;
        Native.fpsLimitSet(limitRate(v));   // at most the display's highest rate
        Profile p = Profile.of(titleId());
        if (p != null && p.usesFpsModeTarget()) Native.fpsCapSet(p.fpsModeTarget(onScreen(v)));   // the native engine mode with the live cap
    }
    private String settingsEnv(String id, Pack pack, List<String> env) {   // pass the pack build for FPSLocker selection
        // Game resolution: the game's own setting, else the main screen's: the window size the host gives the game (window_fn), or the graphics scale and operation
        // mode that give that size (graphics_scale rows), as its profile says (Profile.resolutionEnv); nothing for a game with neither
        Profile prof = Profile.of(id);
        ScreenMode.env(this, id, env);   // Console mode (DM_OPMODE) for a game whose Resolution does not set it
        ResScale.env(this, id, env);   // Resolution scale (DM_RES_SCALE) when it is not 1x
        dev.peanuts.companion.Companion.env(this, id, env);   // companions off (PN_COMPANION=off) when the title's Second screen is Off
        dev.peanuts.amiibo.AmiiboSwitch.env(this, id, env);   // amiibo (PN_AMIIBO=1) only for a game the player turned it on for (#582); any other keeps hle_sdk16.c's nfc and nfp
        dev.peanuts.shaders.HostWatch.env(this, id, env);   // Smoother next start: the Peanuts tab's backend (ShaderWatch) in the game's process
        if (prof != null) env.addAll(prof.resolutionEnv(Prefs.startWindow(this, id)));   // a Resolution preset's window, else Game resolution's (Prefs.startWindow, ResPresets)
        {   // Time of day (the launcher's System › Time of day): the host's DM_TIME, so a game with a day/night cycle can be started at a chosen time
            String tod = Prefs.timeOverride(this);
            if (!tod.isEmpty()) env.add("DM_TIME=" + tod);
        }
        if (prof != null && prof.vegetationDetail && !Prefs.fullVegetation(this, id)) env.add("DM_VK_VEGETATION=0");
        if (prof != null) env.addAll(prof.optionsEnv(optEnv -> Prefs.gameOption(this, id, optEnv)));
        // DM_VK_TU_FLUSHALL=1 (a game option) is TU_DEBUG=flushall, added here with the option's line: Turnip reads TU_DEBUG once, at the process's first Vulkan
        // device (the readiness check's), so a setenv in the host comes too late; a TU_DEBUG line of env.txt or the game's settings comes later and wins
        if (env.contains("DM_VK_TU_FLUSHALL=1")) env.add("TU_DEBUG=flushall");
        // DM_VK_IR3_NOPREAMBLE=1 (a game option) is IR3_SHADER_DEBUG=nopreamble for the same reason: Turnip's shader compiler reads it once, at its first device
        if (env.contains("DM_VK_IR3_NOPREAMBLE=1")) env.add("IR3_SHADER_DEBUG=nopreamble");
        // DM_VK_BAR_SPLIT=1 (a game option; an option can only say 1) is DM_VK_BAR_KEEP=0: the replay ends the draw pass at every game barrier. A DM_VK_BAR_KEEP
        // line of env.txt or the game's settings comes later and wins
        if (env.contains("DM_VK_BAR_SPLIT=1")) env.add("DM_VK_BAR_KEEP=0");
        Lsfg.env(this, id, env);   // frame generation: the user's Lossless.dll and the settings (on / off: the game's own, else Settings')
        GameUpscaler.env(this, id, env);   // the Upscaler (Game settings, the in-game panel): the game's own upscaler and the present's scaling
        env.add(CrtFilter.line(this, id));   // the CRT filter (Settings › Display, Game settings, the in-game panel; CrtFilter)
        if (Prefs.drsGame(id)) { int[] drs = Prefs.DRS[Prefs.drs(this, id)]; env.add("DM_DRS=" + drs[0] + "," + drs[1]); }   // dynamic resolution range (Prefs.DRS)
        fpsModeAtStart = onScreen(Prefs.paceCap(this, id));   // what runs, a stored 120 on a 60 Hz display runs at 60 (fps_plan_120 then starts its 60 fps mode)
        // a cap that starts a variant (Profile.fpsVariant: Animal Crossing: New Horizons' 60 fps speed fix) runs it only when the pack holds it complete
        // (Pack.variantReady: its code cuts matched this main build and its RomFS rows the player's files); else the game starts as it is, Game owned, and says why
        fpsVariantAtStart = null; fpsVariantMissing = false;
        if (prof != null && prof.hasFpsVariant() && Prefs.limited(id) && fpsModeAtStart != FrameRateCaps.GAME_OWNED) {
            String fv = prof.fpsVariant(FrameRateCaps.limitRate(fpsModeAtStart, Prefs.displayMaxHz(getDisplay())));
            if (fv != null && pack != null && pack.variantReady(fv)) fpsVariantAtStart = fv;
            else if (fv != null) {   // a cap without a variant of its own (Ys X: Nordics' 30; its 60 starts one) starts the game's own code at that cap, not Game owned
                fpsVariantMissing = true;
                fpsModeAtStart = FrameRateCaps.GAME_OWNED;
                String note = "[nxlaunch] frame rate: the build has no complete " + fv + " variant (pack.tsv variant row and " + fv + "/main.patched.bin): started Game owned";
                // the 60 only the default (FrameRateCaps.defaultLimit), not the player's pick: the log line alone, no toast (the game as it is works)
                List<String> to = Prefs.chosenFpsCap(this, id) ? unknownNotes : quietNotes;
                if (!to.contains(note)) to.add(note);   // settingsEnv runs for the readiness check too
            }
        }

        // a supported update may lack this game's reviewed FPSLocker plan.
        String mainBuild = BuildCheck.builds(pack).get("main");
        boolean hasFpsPlan = prof == null || prof.fpsLockerPlanMatches(mainBuild);
        gameOwnedAtStart = !hasFpsPlan || Prefs.limited(id) && fpsModeAtStart == FrameRateCaps.GAME_OWNED;
        if (gameOwnedAtStart) env.add("DM_MAIN_HANDOFF_NOTIFY=0");   // Game owned runs without the host's timing; the host default (on) is for host-managed pacing
        else if (prof != null && prof.threadTuningMatches(Build.MODEL, mainBuild)) env.add("DM_MAIN_HANDOFF_NOTIFY=1");
        if (prof != null && !prof.ueMalloc.isEmpty()) env.add("DM_UE_MALLOC=" + prof.ueMalloc);   // the profile's ue_malloc rows; the host matches the main build (hle_uemalloc.c)
        if (prof != null && prof.fpsPlan120.isEmpty() && (!prof.fpsLocker.isEmpty() || !prof.fpsLockerPlan.isEmpty()) && !gameOwnedAtStart) env.add("DM_FPSLOCKER_INTERVAL=1");
        if (prof != null && hasFpsPlan && !prof.fpsLockerPlan.isEmpty()) env.add("DM_FPSLOCKER_PLAN=" + prof.fpsLockerPlan);   // only pass a plan the loader can apply
        if (prof != null && prof.fpsPlan120.isEmpty() && !prof.fpsLocker.isEmpty() && !gameOwnedAtStart) env.add("DM_FPSLOCKER=" + prof.fpsLocker);
        if (prof != null && !prof.fpsLocks.isEmpty()) env.add("DM_FPS_LOCK_ROWS=" + prof.fpsLocks);   // the engine frame-limit rows, whatever the start (the host applies them only at a cap: DM_FPS_TARGET)
        if (prof != null && !prof.drsFloors.isEmpty()) env.add("DM_DRS_FLOOR_ROWS=" + prof.drsFloors);   // the dynamic-resolution floor rows, whatever the start (the host applies the floor only with DM_DYNAMIC_RESOLUTION=1)
        int cap = Prefs.fpsCap(this, id);   // the game's own frame rate cap (its in-game panel, its Game settings), else the main screen's (unset: the profile's fps_target)
        if (gameOwnedAtStart) {
            env.add("DM_FPSLOCKER="); env.add("DM_FPSLOCKER_OWNED=1"); env.add("DM_FPSLOCKER_INTERVAL=0"); env.add("DM_FPS_TARGET=0"); env.add("DM_FPS_LIMIT=0");
            env.add("DM_PRESENT_INTERVAL=game"); env.add("DM_PRESENT_HZ=60"); env.add("DM_VSYNC_HZ=60"); env.add("DM_FPS_DECOUPLE=0");
        } else if (prof != null && !prof.fpsPlan120.isEmpty()) {
            env.addAll(prof.fpsModeEnv(fpsModeAtStart));
        } else if (Prefs.paced(id)) {   // speed follows the measured rate: presents on the host's own tick at the display's refresh rate, no interval locking, and a frame limit (Prefs.PACE_CAPS)
            int pace = Prefs.paceCap(this, id);
            env.add("DM_PRESENT_INTERVAL=display"); env.add("DM_PRESENT_HZ=" + displayHz()); env.add("DM_FPS_TARGET=0"); env.add("DM_FPS_LIMIT=" + limitRate(pace));
            if (!Prefs.decouple(this, id)) env.add("DM_FPS_DECOUPLE=0");   // Full game speed at low frame rates off (the in-game panel changes it live)
        } else if (Prefs.limited(id)) {   // a profile's default frame limit (fps_limit), which the host applies itself: only the player's own choice is passed (60 fps = none: the game's own interval)
            if (prof != null && prof.usesFpsModeTarget()) env.add("DM_FPS_TARGET=" + prof.fpsModeTarget(fpsModeAtStart));   // select the native engine mode on launch
            int maximum = Prefs.paceMax(id);
            if (maximum > 60 || prof != null && prof.optInPresentRate()) {   // keep presentation and the guest's vsync event on the same high tick for live cap changes; opt-in present pacing up to 60 too (display-paced, as its profiles were measured: Star Ocean The Second Story R README)
                int hz = capDisplayHz(maximum);
                env.add("DM_PRESENT_HZ=" + hz); env.add("DM_VSYNC_HZ=" + hz);
                // Keep the elapsed-time target while changing display cadence.
                if (prof == null || !prof.elapsedFrameStep) env.add("DM_FPS_TARGET=0");
                if (prof != null && (prof.optInPresentRate() || prof.elapsedFrameStep)) env.add("DM_PRESENT_INTERVAL=display");
            }
            // and a game that starts at its default limit (FrameRateCaps.defaultLimit), which its profile's own limit (none for opt-in present pacing) is not
            if (Prefs.chosenFpsCap(this, id) || FrameRateCaps.ownedBefore(prof)) { int pace = Prefs.paceCap(this, id); env.add("DM_FPS_LIMIT=" + limitRate(pace)); }   // limitRate, at most the display's highest rate
        } else if (cap >= 0) env.add("DM_FPS_TARGET=" + cap);
        if (prof != null && prof.thermalCap) env.add("DM_THERMAL_CAP=1");   // thermal_cap: rates above 30 hold 30 while the phone is hot (opt-in; an env.txt DM_THERMAL_CAP=0 comes later and wins)
        if (prof != null && prof.elapsedFrameStep) env.add("DM_FPS_ELAPSED_STEP=1");   // fps_step_elapsed: the host steps the game clock by elapsed time at a cap (loader.c dm_fps_state_apply; an env.txt line comes later and wins)
        if (Prefs.steps(id) && Prefs.hold60(this, id)) env.add("DM_FPS_HOLD60=1");   // Hold 60 fps: one step a frame at the cap of 60 (the in-game panel changes it live)
        String gpuNote = GpuDriver.env(this, id, env);   // the game's GPU driver, else the main screen's (DM_VK_DRIVER)
        dev.peanuts.overlay.Hud.driver(GpuDriver.selected(this, id) != null ? GpuDriver.selected(this, id).label() : Readiness.driverWord(Prefs.facts(this, Recommend.SYSTEM)));   // the overlay's DRV row
        String ts = Prefs.gpuTs(this, id);   // Game settings › GPU timing; unset: the profile's gpu_timestamps (a DM_NVN_GPU_TS line of env.txt or the game's own lines comes later and wins)
        if (ts != null) env.add("DM_NVN_GPU_TS=" + ts);
        // the Xbox button label swap (DM_XBOX_LABELS, DM_PAD_LABELLED=2) is removed (owner 2026-11-26); both stay as Advanced switches
        if (Prefs.instancedDraws(this, id)) env.add("DM_VK_INSTANCE=1");   // Game settings › Instanced draws
        if (Prefs.classicPasses(this, id)) env.add("DM_VK_CLASSIC_RP=1");   // Game settings › Classic render passes
        if (Prefs.skipLayersGame(id) && Prefs.skipLayers(this, id)) env.add("DM_VK_SKIP_FS=" + Prefs.skipLayersKeys(id));   // Game settings › Speedhack: Turn off hidden layers
        env.add("DM_VK_PSO_ASYNC=" + (Prefs.psoAsync(this, id) ? 2 : 0));   // Game settings › Background pipelines (an env.txt line of the player's comes later and wins)
        if (Prefs.ramSaver(this, id)) { env.add("DM_MEM_FILEBACK=1"); env.add("DM_MEM_FILEBACK_KINDS=shader,texture"); }   // Game settings › RAM saver: texture pools in a file in TMPDIR, the cache folder (vka_mem.c "File-backed pools"); lines of env.txt or the game's own come later and win
        String padMap = Prefs.padMap(this, id);   // Button mapping (Game settings, Settings): wins over the label swap's A/B for the buttons it names
        if (!padMap.isEmpty()) env.add("DM_PAD_MAP=" + padMap);
        env.add("DM_MOTION_SENS=" + Prefs.motionFactor(this, id));   // Game settings › Controls › Motion sensitivity (the phone's gyro, 50 % unless the player chose; env.txt lines come later and win)
        if (Prefs.stretch(this, id)) env.add("DM_VK_STRETCH=1");   // Game settings › Display › Stretch to screen (or the in-game panel's Picture rows)
        String aspect = Prefs.aspect(this, id), variant = aspect == null || Profile.of(id) == null ? null : Profile.of(id).aspectVariant(aspect);
        // aspect_plan rows (aspect_plan.h) are exact-build: pass them, and a shape, only for a main build they name
        boolean aspectPlanOk = prof == null || prof.aspectPlanMatches(BuildCheck.builds(pack).get("main"));
        if (prof != null && aspectPlanOk && !prof.aspectPlan.isEmpty()) env.add("DM_ASPECT_PLAN=" + prof.aspectPlan);
        runFill = aspectPlanOk && variant == null && ScreenShape.CHOICE.equals(aspect) && GameSettings.fillable(Profile.of(id), BuildCheck.builds(pack).get("main"));   // Display > Fill at this start
        if (fpsVariantAtStart != null) {   // the frame rate's variant (its code; its RomFS overlay goes in with the start's other overlays) wins over an aspect variant: one main a run
            env.add("DM_PATCH_VARIANT=" + fpsVariantAtStart);
            env.add("DM_PRESENT_INTERVAL=display");   // the variant is made for one frame a display tick (Animal Crossing: New Horizons' mod sets the swap interval to 1)
            if (variant != null) shapeNote = "[nxlaunch] aspect ratio: the " + variant + " variant is not started with the frame rate's " + fpsVariantAtStart + " variant";
            variant = null;
        }
        if (variant != null) {   // Game settings › Aspect ratio: the pack's native-aspect modules (<pack>/<variant>/, loader.c) and the picture shown at that aspect
            env.add("DM_PATCH_VARIANT=" + variant);
            env.add("DM_VK_PICTURE_ASPECT=" + aspect);
        } else if (!aspectPlanOk) {   // aspect_plan rows that do not cover this pack's main build: the game as shipped, not a squeezed picture
            shapeNote = "[nxlaunch] aspect ratio: the profile's aspect rows are for another game version; 16:9 kept";
        } else if (aspect != null && Profile.of(id) != null && Arrays.asList(Profile.of(id).cameraAspects.split(",")).contains(aspect)) {   // a shape the host's camera patch follows (game.tsv aspect rows): the picture at that shape, no variant
            env.add("DM_VK_PICTURE_ASPECT=" + aspect);
        } else if (ScreenShape.CHOICE.equals(aspect) && GameSettings.fillable(Profile.of(id), BuildCheck.builds(pack).get("main"))) {   // fillable, so aspect_plan rows alone do (Display › Fill)   // Screen shape: the window's own shape (ScreenShape), read now, once; a 16:9-ish window passes nothing
            android.graphics.Rect b = getWindowManager().getCurrentWindowMetrics().getBounds();
            String shape = ScreenShape.ratio(b.width(), b.height(), orientationFixed());
            if (shape != null) env.add("DM_VK_PICTURE_ASPECT=" + shape);
            shapeNote = ("[nxlaunch] aspect ratio: screen shape, window " + b.width() + "x" + b.height() + (orientationFixed() ? " (landscape)" : "") + (shape == null ? ": about 16:9, nothing passed" : " -> " + shape));
        }
        int picSize = Prefs.pictureSize(this, id);   // the in-game panel's Picture size; 100 (the default) is not passed
        if (picSize < PictureFit.SIZE_MAX) env.add("DM_VK_PICTURE_SIZE=" + picSize);
        int langs = gameLanguages(getIntent().getStringExtra("game"));   // the game's NACP languages: a language it lacks becomes one it has, as on the console   // #639
        String lang = GameLanguage.env(Prefs.gameLang(this, id), GameSettings.phoneTag(), langs);   // Game settings › Game language: the phone's by default (a DM_LANG line of the user's wins)
        if (lang != null) env.add(lang);
        langNote = lang != null && !lang.equals(GameLanguage.env(Prefs.gameLang(this, id), GameSettings.phoneTag()))   // #639
                ? "[nxlaunch] game language: " + lang + " (the game's NACP languages 0x" + Integer.toHexString(langs) + " lack the one asked for)" : null;
        env.addAll(Users.env(Users.list(this), dev.peanuts.users.WhoPlaysActivity.startUser(this, getIntent(), Users.defaultUid(this))));   // Settings › Users: the users the game's account calls list and its user selector offers (hle_account.c), and the one it starts with: the one Who's playing? picked
        return gpuNote;
    }
    private String readinessLine;
    private String badDriverLine;   // KnownDrivers.logLine of the driver the check ran, null for none
    private static final long READINESS_WAIT_MS = 8000;

    /** true: the start waits for the check (it calls start() again when the player may go on) */
    private boolean readinessHold(String id, Pack pack) {   // pass the pack build for FPSLocker selection
        if (readinessDone) return false;
        File files = getExternalFilesDir(null);
        Prefs.pinDriver(this, id);   // a recommended driver stays the one this check probes for the whole start (Prefs.pinDriver)
        // the game's environment as start() will set it (the launcher's settings, then the user's lines, which win), less the paths start() sets: the check makes the
        // process's first Vulkan device, and a driver reads some variables only then (FD_DEV_FEATURES, TU_DEBUG: GitHub #40)
        List<String> genv = new ArrayList<>();
        settingsEnv(id, pack, genv);   // pass the pack build for FPSLocker selection
        genv.addAll(AdvancedSettings.lines(this, id, PROTECTED));   // Advanced rows come before env.txt's lines
        genv.addAll(quietEnv(new File(files, "env.txt")));
        genv.addAll(envLines(Prefs.gameEnv(this, id)));
        genv.addAll(quietEnv(new File(files, "env-" + id + ".txt")));
        String[] denv = Readiness.gameEnv(genv, PROTECTED);
        readinessEnv = denv.length;
        probedChoice = probedChoice(denv, id);
        overlay.setText(getIntent().getStringExtra("name") + ": checking this phone's GPU…");
        final boolean[] answered = {false};
        Runnable decide = () -> {   // on the UI thread, once: with the facts, or without them after READINESS_WAIT_MS
            if (answered[0] || isFinishing()) return;
            answered[0] = true;
            readinessDecide(id, probeFacts);
        };
        new Thread(() -> { probeFacts = Native.readiness(denv); probeDone = true; ui.post(decide); }, "nxreadiness").start();
        ui.postDelayed(() -> { if (!probeDone) probeFacts = "unchecked=the GPU check did not answer in " + READINESS_WAIT_MS / 1000 + " s"; decide.run(); }, READINESS_WAIT_MS);
        return true;
    }
    private volatile String probeFacts;
    private String probedChoice;   // the driver choice the check probes (Recommend.SYSTEM or a folder name), null when a user line picks another: its facts are then not kept

    /** The driver choice the check's environment loads: the launcher's own (Prefs.driverChoice), the system driver for a user line DM_VK_DRIVER=system, else null (Recommend.probedChoice) */
    private String probedChoice(String[] denv, String id) {
        String line = null;
        for (String kv : denv) if (kv.startsWith("DM_VK_DRIVER=")) line = kv;
        GpuDriver.Info i = GpuDriver.selected(this, id);
        String own = i == null ? null : "DM_VK_DRIVER=" + i.dir.getPath();
        return Recommend.probedChoice(line, own, Prefs.driverChoice(this, id));
    }
    private volatile boolean probeDone;

    private List<String> quietEnv(File f) {
        try { return f.isFile() ? envLines(new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8)) : new ArrayList<>(); }
        catch (IOException | SecurityException e) { return new ArrayList<>(); }
    }

    private void readinessDecide(String id, String vulkan) {
        Profile p = Profile.of(id);
        Map<String, String> f = Readiness.merge(vulkan, ReadinessActivity.ramGib(this), Build.VERSION.SDK_INT);
        if (probedChoice != null) Prefs.rememberFacts(this, probedChoice, vulkan);   // what the recommended settings match on (Recommend), for this driver
        List<Readiness.Check> l = new ArrayList<>();
        Readiness.Check st = Readiness.status(p != null ? p.status : null);
        if (st != null) l.add(st);
        l.addAll(Readiness.evaluate(f, Readiness.parseReqs(p != null ? p.reqs : null)));
        rFacts = f;
        rChecks = l;
        readinessLine = Readiness.summary(id, f, l);
        // a known bad driver build (KnownDrivers) on this GPU, by the driver's own driverInfo (else the launcher's pick's meta.json): one [RED] line
        GpuDriver.Info picked = GpuDriver.selected(this, id);
        boolean ownPick = picked != null && picked.dir.getName().equals(probedChoice);
        KnownDrivers.Bad bad = ownPick ? KnownDrivers.find(f, null, picked.name, picked.description, picked.version) : KnownDrivers.find(f, null);
        badDriverLine = bad == null ? null : KnownDrivers.logLine(bad, ownPick ? picked.label() : null);

        String report = Readiness.report(ReadinessActivity.header(this, (p != null ? p.name + " " : "") + id + " (start-up check)"), f, l);
        try { Files.write(new File(getExternalFilesDir(null), "readiness-" + id + ".txt").toPath(), report.getBytes(StandardCharsets.UTF_8)); } catch (IOException ignored) { /* the screen's report leaves it out */ }
        readinessDone = true;
        List<Readiness.Check> fails = Readiness.of(l, Readiness.Status.FAIL), warns = Readiness.of(l, Readiness.Status.WARNING);
        String gpu = "GPU: " + Readiness.gpu(f) + "\nMemory: " + f.get("ram_gib") + " GiB as Android reports it.";
        // The notice is short (what is missing, by name); Details has each item's sentence, the GPU and Copy report
        if (!fails.isEmpty()) {
            StringBuilder m = new StringBuilder("Missing: ");
            for (Readiness.Check c : fails) m.append(c.title).append(", ");
            m.setLength(m.length() - 2);
            if (dev.peanuts.build.ShaderCapture.active(this)) {   // report preparation failure to Build, no Play prompt
                boolean otherDriver = !Readiness.failed(fails, "android.sdk") && (Readiness.customDriversFit(f) || dev.peanuts.ui.MaliDriver.arm(f));
                fail(dev.peanuts.build.ShaderCapture.notReady(m.toString(), otherDriver, readinessLine));
                return;
            }
            // Without placed memory maps the GPU sees none of the game's memory: draws are off (vka_draw.c), so the result is certain, not "may"
            boolean placed = false;
            for (Readiness.Check c : fails) placed |= "ext.VK_KHR_map_memory2".equals(c.fact) || "ext.VK_EXT_map_memory_placed".equals(c.fact) || "feature.memoryMapPlaced".equals(c.fact);
            GpuDriver.Info drv = GpuDriver.selected(this, id);
            boolean custom = Readiness.customDriversFit(f);   // the custom drivers are Adreno drivers: no help on another GPU (its reported vendor ID)
            // Android 12 (API 31/32): the app runs there, games need Android 13 (Readiness's android.sdk row fails only below 33): said plainly, in place of the rest
            boolean android12 = Build.VERSION.SDK_INT < 33 && Readiness.failed(fails, "android.sdk");
            if (android12) m.append(android12Note(custom));
            else if (placed && dev.peanuts.ui.MaliDriver.arm(f)) m.append(dev.peanuts.ui.MaliDriver.advice(drv == null ? null : drv.label(), f));   // on Mali a PanVK build with placed maps, never System (#262)
            else if (placed && drv == null && !custom) m.append(".\n\nThis GPU's own driver has no placed memory maps, so nothing is drawn: the screen stays black while the game runs. "
                    + "The custom drivers the app can install are for Adreno GPUs only, so this phone cannot draw the game yet.");
            else if (placed) m.append(".\n\nWith this GPU driver (").append(drv == null ? "System" : drv.label()).append(") nothing is drawn: the screen stays black while the game runs. ")
                    .append(drv == null ? "Pick a custom driver that has placed memory maps" : "Pick System (the phone's own driver)")
                    .append(" in Settings › GPU driver, or in this game's Game settings.");
            else m.append(custom ? ".\n\nThe game may stop or draw wrongly. A custom GPU driver (Settings › GPU driver) may help." : ".\n\nThe game may stop or draw wrongly.");
            readinessDialog("Not ready for this game", m.toString(), details(fails, warns, gpu), report, placed ? "Start anyway (black screen)" : "Try anyway", true);
        } else {   // warnings only ("Ready, with limits"): no notice at the start, it stopped every start; the log has the line (readinessLine) and Settings › Readiness check the details
            start();
        }
    }

    // Android 12's start-up notice (readinessDecide), after the "Missing: ..." list
    static String android12Note(boolean adreno) {
        return "\n\nAndroid 12: games need Android 13 or newer"
                + (adreno ? ", or a Snapdragon GPU driver that provides Vulkan 1.3 (Settings › GPU driver). Without one the game may stop at start or draw nothing."
                          : ". The custom GPU drivers are for Snapdragon (Adreno) GPUs only, so they cannot help on this phone.")
                + "\n\nThe rest of the app works on Android 12: library, settings, imports and saves.";
    }


    /** The Details of the start-up notice: each failure and warning with its sentence, then the GPU and memory */
    private static String details(List<Readiness.Check> fails, List<Readiness.Check> warns, String gpu) {
        StringBuilder m = new StringBuilder();
        for (Readiness.Check c : fails) m.append("✕ ").append(c.title).append(": ").append(c.message).append("\n\n");
        for (Readiness.Check c : warns) m.append("! ").append(c.title).append(": ").append(c.message).append("\n\n");
        return m.append(gpu).toString();
    }

    /** What the notice was about (the warnings, the GPU and driver): "Don't show again" holds until one of them changes */
    private static String warnKey(Map<String, String> f, List<Readiness.Check> warns) {
        StringBuilder s = new StringBuilder(Readiness.gpu(f));
        for (Readiness.Check c : warns) s.append('|').append(c.title);
        return Integer.toHexString(s.toString().hashCode());
    }

    /**
     * The start-up notice. Required items missing: Try anyway, Back, Details. Only degraded items: Continue (one tap), with "Don't show this again" (until the GPU,
     * the driver or the warnings change), Back and Details; Settings › Readiness check shows the details again at any time.
     */
    private void readinessDialog(String title, String msg, String details, String report, String go, boolean required) {
        String id = titleId();
        android.widget.CheckBox again = required ? null : new android.widget.CheckBox(this);
        AlertDialog.Builder b = new dev.peanuts.ui.Sheet(this).setTitle(title).setCancelable(false).setNeutralButton("Details", null);
        if (again == null) b.setMessage(msg);
        else {
            dev.peanuts.ui.Sheet.Body box = new dev.peanuts.ui.Sheet.Body(this);   // Sheet scrolls it: a short screen with several warnings still reaches the box
            box.text(msg + "\n\nDetails are also in Settings › Readiness check.");
            again.setText("Don't show this again");
            box.group(again);
            b.setView(box);
        }
        b.setPositiveButton(go, (d, w) -> {
            if (again != null && again.isChecked())
                Prefs.of(this).edit().putString(Prefs.gameKey("readiness_seen", id), warnKey(rFacts, Readiness.of(rChecks, Readiness.Status.WARNING))).apply();
            triedAnyway = required;
            start();
        });
        b.setNegativeButton("Back", (d, w) -> end());
        AlertDialog d = b.create();
        // Details opens over the notice and keeps it open; Copy report there keeps Details open
        d.setOnShowListener(x -> d.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener(v -> {
            AlertDialog dd = new dev.peanuts.ui.Sheet(this).setTitle("Readiness check").setMessage(details).setPositiveButton("Close", null).setNeutralButton("Copy report", null).create();
            dd.setOnShowListener(y -> dd.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener(u -> ReadinessActivity.copy(this, report)));
            dd.show();
        }));
        d.show();
    }
    private void noteOwnRate() {
        try {
            String[] f = Native.fpsCapStatus().split(" ");
            if (Integer.parseInt(f[0]) >= 0 && Integer.parseInt(f[2]) > 0) { Prefs.ownRate(this, titleId(), Integer.parseInt(f[1]) == 0); Prefs.hostRates(this, titleId(), Integer.parseInt(f[1])); }   // presenting: main is loaded; the rates too, for the launcher (Prefs.offeredCaps)
        } catch (RuntimeException e) { /* no answer: left as it was */ }
    }

    // ---- Cheats (Game settings › Cheats, Cheats.java): with the switch on, the pack's profile cheat file and the player's imported ones merged into the game's cheats
    // folder with the toggles as <build>.enabled, passed as DM_CHEATS; the in-game panel lists cheatList. Switch off: nothing passed, nothing listed ----
    private List<Cheats.Entry> cheatList = java.util.Collections.emptyList();
    private String cheatNote;   // the log line of the cheats this run started with (after the start, with the save's)
    private List<File> cheatMods; private boolean cheatsMerged;   // the enabled mods' cheats folders of this start (ModCheats); whether cheatsEnv merged them into upstream's folder
    /** The cheats this run started with, for the in-game panel's Cheats section: empty while Game settings › Cheats is off (Cheats.panel) */
    List<Cheats.Entry> cheats() { return cheatList; }

    private void cheatsEnv(String id, Pack pack, File packDir, List<String> env) {
        boolean has = Prefs.cheatsGame(id), on = Prefs.cheats(this, id);
        if (!has || !on) return;
        java.util.Set<String> builds = Cheats.builds16(String.join(" ", pack.builds));
        String build = builds.isEmpty() ? null : builds.iterator().next();
        if (build == null) { unknownNotes.add("[nxlaunch] Cheats: the pack names no main build; this start runs without cheats"); return; }
        File folder = CheatsUi.folder(this, id), shipped = Cheats.packFile(packDir, build);
        try {
            // was Cheats.install(shipped, folder, build, Prefs.cheatsOn(this, id)): the enabled mods' cheat files are in the one list too (ModCheats),
            // the cheats a mod's own .enabled turns on are on the first time they are listed, and a mod's file that cannot be read is a note, not a start without cheats
            java.util.Set<String> con = Prefs.cheatsOn(this, id); int con0 = con.size(); List<String> cnotes = new ArrayList<>();
            List<Cheats.Entry> l = ModCheats.install(shipped, folder, build, con, cheatMods, cnotes);
            if (con.size() != con0) Prefs.cheatsOn(this, id, con);
            for (String n : cnotes) unknownNotes.add("[nxlaunch] Cheats: " + n);

            if (l == null) { unknownNotes.add("[nxlaunch] Cheats: no cheat file for build " + build + (shipped == null ? " in the pack (Prepare again brings the game's own) and none imported" : "")); return; }
            env.addAll(Cheats.env(true, true, folder));
            cheatsMerged = true;   // the mods' cheats are in this folder: no second DM_CHEATS line (start)
            cheatList = Cheats.panel(true, true, l);
            cheatNote = "[nxlaunch] cheats: " + cheatList.size() + " cheats for build " + build + (shipped == null ? " (imported only: the pack has no profile cheat file)" : "") + ", " + Prefs.cheatsOn(this, id).size() + " on" + ModCheats.masters(l);   // and the master codes, which the count leaves out
        } catch (IOException e) { unknownNotes.add("[nxlaunch] Cheats: not set up (" + e.getMessage() + "); this start runs without cheats"); }
    }

    private Map<String, String> rFacts;
    private List<Readiness.Check> rChecks;

    private void start() {
        String id = getIntent().getStringExtra("title_id"), name = getIntent().getStringExtra("name");
        dev.peanuts.ui.StartCover.add(this, rootView, rootView.indexOfChild(pausedView), overlay, this::end);   // Smooth Experience's start screen in place of the log's lines (dev.peanuts.ui.StartCover)
        File game = new File(getIntent().getStringExtra("game")), packDir = new File(getIntent().getStringExtra("pack"));
        File files = getExternalFilesDir(null);
        try {
            Pack pack = Pack.read(packDir);
            String romfs = pack.romfsPath(game);   // a folder's RomFS folder, or <file>.nup:<selector>/romfs (NUP.md)
            if (romfs == null) throw new IOException(Nup.isNup(game) ? game.getName() + " has no " + pack.romfsSelector() + " with a RomFS" : "no RomFS in " + game);
            if (readinessHold(id, pack)) return;   // after the pack's own checks (a missing pack says so first), before the save is locked or anything is written (pack build)
            if (dev.peanuts.play.PlayMode.hold(this, id, overlay, this::start)) return;   // a Local start, or one that may go online, reads its mods' files first, off this thread; then start() again (PlayMode)
            // A .nup used where it is (PickedNup): the host gets a descriptor of it, fd:<n>/<name>, wherever it would get the file's path (DM_ROMFS, the add-on links);
            // it stays open for this process's life, and the host duplicates it for each image it opens (nup_image.h)
            int nupFd = PickedNup.is(this, game.getPath()) ? PickedNup.detachedFd(this, game) : -1;
            if (nupFd >= 0) romfs = PickedPath.forHost(romfs, game, nupFd);
            // The user's lines, read first: the paths the launcher sets cannot be changed by them (guard), but the test app's env-<id>.txt may name a test save folder (one game's file only: a global DM_SAVE would point every game at one save)
            List<String> user = new ArrayList<>(guard(AdvancedSettings.lines(this, id, PROTECTED), "Advanced", false));   // Settings > Advanced and the game's Advanced switches: before env.txt, so its lines and the game's own win
            List<String> envTxt = guard(userEnv(new File(files, "env.txt")), "env.txt", false);
            user.addAll(envTxt);   // diagnostic switches (every game: never DM_SAVE) (DM_SVC=1, DM_FS=1, ...), as the iPhone's Documents/env.txt
            user.addAll(guard(dev.peanuts.play.PlayMode.lines(this, id, LinkPlay.env(this, id)), "Link Play", false));   // Game settings › Link Play (before the typed lines, which win)   // a Local start's lines in place of Link Play's (dev.peanuts.play.PlayMode, Play together)
            List<String> extra = guard(envLines(Prefs.gameEnv(this, id)), "the game's settings", false);
            extra.removeAll(dev.peanuts.build.GameEnv.own(this, false));   // the app's own lines that earlier versions wrote here (OwnEnv): set below, not the player's
            user.addAll(extra);   // the game's own lines (its Game settings): after env.txt, so they win for this game
            List<String[]> fromFiles = new ArrayList<>();   // for the log's [adv] lines
            for (String l : envTxt) fromFiles.add(new String[] {l, "env.txt"});
            for (String l : extra) fromFiles.add(new String[] {l, "Extra environment"});
            advNotes = AdvancedSettings.notes(this, id, PROTECTED, fromFiles);
            user.addAll(guard(userEnv(new File(files, "env-" + id + ".txt")), "env-" + id + ".txt", testApp()));   // and env-<title ID>.txt (adb), the same for one game
            // the save is the application's: a program pack (a Switch 2 Edition's program 1, its pack.tsv's application row) keeps the game's save, as on the console;
            // its temp, logs and host are its own. So every start of it (the card's edition switch, a frontend, a shortcut) plays the same save
            String saveId = pack.application.isEmpty() ? id : pack.application;
            File save = dev.peanuts.build.ShaderCapture.save(this);   // a preparation boot never opens the player's save
            if (save == null) { save = saveDir(files, game, saveId, id); beforeNewBuild(save, game, id, saveId, packDir); }   // beforeNewBuild (#514)
            SaveGuard.start(this);   // the quick menu's Save guard watches the save from its lock on (the Peanuts tab; none for a preparation boot)
            File temp = mkdirs(new File(files, "temp/" + id)), root = mkdirs(new File(files, "root"));   // save is chosen above
            // The DLC links live in internal app storage: the external files folder is shared storage (FUSE), which refuses symbolic links (errno not yet confirmed on a phone; a refused link is now a [RED] line), so
            // every link failed there and no game saw its DLC (peanuts-docs/reference/packing.md "DLC links in shared storage"). Their targets stay where they are
            File aoc = aocLinks(mkdirs(new File(getFilesDir(), "aoc/" + id)), game, pack, nupFd);
            Pack.removeDir(new File(files, "aoc/" + id));   // the folder earlier builds used (empty, or links on a device that took them)
            log = new File(LogProvider.dir(this), id + "-" + new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.ROOT).format(new Date()) + ".log");
            pruneLogs(id);
            ExitWatch.log(log);
            List<String> env = new ArrayList<>(List.of(
                    "DM_ROMFS=" + romfs, "DM_SAVE=" + save, "DM_TEMP=" + temp, "DM_ROOT=" + root, "DM_AOC_DIR=" + aoc,
                    "HOME=" + files, "TMPDIR=" + getCacheDir(), "DM_BUILD_COMMIT=" + BuildConfig.NX_COMMIT,
                    "DM_CTL=" + new File(files, "ctl.txt"), "NX_EXIT_RECORD=" + ExitWatch.record(this)));   // live control lines (peanuts-docs/development/android/TESTING.md "Live control", tools/nxctl.sh); DM_CTL= in env.txt turns it off
            env.addAll(dev.peanuts.build.GenericProfile.envLines(this, id, packDir));   // packDir: a modded variant's own profile.bin (GenericProfile)   // -PnxGenericHost=true DM_PROFILE_PATH/DM_PROFILE_SEED; empty list otherwise
            if (Pack.guestVulkan(id)) {  // authorize guest Vulkan only for a verified build, not an env.txt override.
                String why = Pack.libraryProblem(packDir, id);
                if (why != null) throw new IOException(why);
                env.add("DM_GUEST_VULKAN=" + id);
            }
            // direct NSP/XCI runtime launch needs DM_NX_KEYS (prod.keys in app files)
            if (romfs.startsWith("nsp:") || dev.peanuts.build.NspDirect.isDirect(game)) {
                File nxKeys = dev.peanuts.PeanutsPrefs.keysFile(this);
                if (!nxKeys.isFile() || nxKeys.length() == 0) throw new IOException("prod.keys is missing: add your keys in Settings › Console before launching a direct NSP/XCI game.");
                env.add("DM_NX_KEYS=" + nxKeys.getPath());
            }

            env.add(0, "NX_BUILD_TAG=" + Prefs.buildTag(this) + " \u00b7 signer " + Prefs.signerId(this));   // nxlaunch.c writes it as the log's first line; the signer says which key signed the APK (Signer)
            // a program pack (a Switch 2 Edition's program 1): each program index's RomFS for the indexed MountRom (hle_fs.c DM_ROMFS_PROGRAM_<i>; 0 is the game's, "conorig")
            for (Map.Entry<Integer, String> e : pack.romfsProgramPaths(game).entrySet())
                env.add("DM_ROMFS_PROGRAM_" + e.getKey() + "=" + e.getValue());
            try (java.io.InputStream fin = getAssets().open(GameFonts.ASSET)) {   // the shared-font stand-in (third_party/fonts): the host serves it instead of the phone's own fonts; a DM_FONT_DIR line of the user's comes later and wins
                File fontDir = new File(getFilesDir(), "fonts");
                GameFonts.place(fontDir, GameFonts.STANDARD, Streams.readAll(fin));   // Android 12 (Streams: the same call from API 33)
                env.add(GameFonts.envLine(fontDir));
            } catch (IOException e) { unknownNotes.add("[nxlaunch] the shared font stand-in is not placed (" + e.getMessage() + "): the host uses the phone's own fonts"); }
            try (java.io.InputStream fin = getAssets().open(GameFonts.EXT_ASSET)) {   // the button icons in game text (shared-font type 5: hle_sdk16.c), in the same folder; without it they draw as '?'
                GameFonts.place(new File(getFilesDir(), "fonts"), GameFonts.EXT, Streams.readAll(fin));   // Android 12 (Streams: the same call from API 33)
            } catch (java.io.FileNotFoundException e) {   // an APK built without fontTools: the host's [YELLOW] line says so
            } catch (IOException e) { unknownNotes.add("[nxlaunch] the button-icon font is not placed (" + e.getMessage() + "): button icons in game text draw as '?'"); }
            env.addAll(dev.peanuts.build.GameEnv.own(this, true));   // the Miis, the users' pictures, the firmware's fonts and MiiModel (OwnEnv); a line of the player's comes later and wins
            String gpuNote = settingsEnv(id, pack, env);   // pass the pack build for FPSLocker selection
            cheatsMerged = false;   // decided anew at each start (this screen's object may start a game again)
            File modHome = dev.peanuts.build.NspDirect.gameHome(game);   // mods beside direct/, .nup, or inside folder dump
            cheatMods = dev.peanuts.mods.ModRuntime.cheatsDirs(modHome, id, packDir);   // for cheatsEnv (ModCheats)
            cheatsEnv(id, pack, packDir, env);
            // The 3D scene (Game settings › Resolution, ResPresets; Advanced › 3D scene, SceneRes): the chosen RomFS overlay in the pack, made by the pack step from the player's files,
            // or the chosen game arguments (scene_arg); a DM_ROMFS_OVERLAY or DM_GAME_ARGS_ADD line of the user's comes later and wins
            Profile sceneProf = Profile.of(id);
            tuneMainThread = sceneProf != null && sceneProf.threadTuningMatches(Build.MODEL, BuildCheck.builds(pack).get("main"));
            List<SceneRes.Preset> scenes = SceneRes.presets(sceneProf);
            List<ResPresets.Preset> resPresets = ResPresets.presets(sceneProf);
            String sceneNote = null;
            String sceneName = Prefs.startScene(this, id);
            ResPresets.Preset rp = ResPresets.of(resPresets, sceneName);
            File sceneOverlay = null;   // mods (the scene overlay, kept for the mods' line below)
            if (rp != null) {   // a preset with a scene of its own: its overlay is named by its id
                File ov = SceneRes.overlay(pack.scenes, packDir, rp.id);
                if (ov != null) env.add(SceneRes.envLine(ov));
                sceneNote = SceneRes.note(rp.id, rp.label + " \u00b7 " + rp.detail(), ov);
                sceneOverlay = ov;   // mods (see below)
            } else if (!scenes.isEmpty()) {   // an overlay (scene_scale), or game arguments the engine takes (scene_arg: DM_GAME_ARGS_ADD, nothing in the pack)
                File ov = SceneRes.overlay(scenes, pack.scenes, packDir, sceneName);
                if (ov != null) env.add(SceneRes.envLine(ov));
                String argLine = SceneRes.argLine(scenes, sceneName);
                if (argLine != null) env.add(argLine);
                sceneNote = SceneRes.note(scenes, sceneName, ov);
                sceneOverlay = ov;   // mods (see below)
            }
            // Mods (DESIGN-MODS.md) \u2014 the enabled mods' romfs, highest-priority first, ahead of the scene overlay above (hle_fs.c:222-223
            // DM_ROMFS_OVERLAY is ':'-separated, first root to have the file wins, hle_fs.c:375-388/1289-1326); replaces the scene's own line above
            // only when a mod actually has a romfs (env is applied setenv-overwrite style, so the last DM_ROMFS_OVERLAY line here wins \u2014 same rule
            // the scene comment above already relies on for the user's own env.txt). DM_CHEATS stages the enabled mods' cheats into one folder
            // (hle_cheats.c reads a single flat folder by build ID); a "code" mod's exefs/exefs_patches never reach this process at all.
            String modOverlay = dev.peanuts.mods.ModRuntime.romfsOverlayEnv(this, modHome, id, sceneOverlay, packDir);   // mods beside the game; packDir: a code mod's files only with its build
            if (modOverlay != null) env.add(modOverlay);
            String modShaders = dev.peanuts.mods.ModRuntime.shadersEnv(modHome, id, packDir, BuildConfig.NX_DMSH_VK_CHAIN);   // the same mods' own shaders (vka_shader.c)
            if (modShaders != null) env.add(modShaders);
            env.addAll(dev.peanuts.mods.ModRuntime.addOnOverlayEnv(modHome, id, packDir));   // mods for the game's add-on content (#633)
            env.addAll(dev.peanuts.mods.ModRuntime.sdcardEnv(modHome, id, packDir));   // the SD card, with the mods' SD card files first (Cobalt)
            File fpsRomfs = fpsVariantAtStart == null ? null : pack.variantRomfs(fpsVariantAtStart);   // the frame rate variant's game data (made by the pack step from the player's own files), first: its code needs it
            if (fpsRomfs != null) {
                String chain = null;
                for (String kv : env) if (kv.startsWith(SceneRes.ENV + "=")) chain = kv.substring(SceneRes.ENV.length() + 1);   // the line in force so far (the mods' or the scene's): kept after it
                // the enabled mods' copies of the variant's files, merged into the variant's (VariantMerge), ahead of it: else the variant's copy hid the mod's whole file
                dev.peanuts.mods.VariantMerge.Result merged = dev.peanuts.mods.VariantMerge.merge(fpsRomfs, pack.variantOriginals(fpsVariantAtStart),
                        dev.peanuts.mods.ModRuntime.romfsDirs(modHome, id, packDir),   // direct NSP/XCI mod home
                        new File(getFilesDir(), "mods_stage/" + id.toUpperCase(java.util.Locale.ROOT) + "/variant-romfs"), fpsVariantAtStart);
                for (String n : merged.notes) if (!quietNotes.contains(n)) quietNotes.add(n);
                env.add(SceneRes.ENV + "=" + (merged.root != null ? merged.root.getPath() + ":" : "") + fpsRomfs.getPath() + (chain != null && !chain.isEmpty() ? ":" + chain : ""));
            }
            // The UI at the picture's shape (pack_android.py ui_overlay): the game's widgets re-anchored for a shape other than 16:9, a RomFS overlay made from the player's
            // files. Its one file (a patch pak of its own name) is in no other root, so it goes after the line in force so far (the mods', the scene's, the variant's)
            String uiOverlay = Pack.uiOverlay(pack, packDir, env);
            if (uiOverlay != null) {
                String chain = null;
                for (String kv : env) if (kv.startsWith(SceneRes.ENV + "=")) chain = kv.substring(SceneRes.ENV.length() + 1);
                env.add(SceneRes.ENV + "=" + (chain != null && !chain.isEmpty() ? chain + ":" : "") + uiOverlay);
            }
            String modCheats = dev.peanuts.mods.ModRuntime.cheatsEnv(this, modHome, id, packDir);   // mods beside the game; a code mod's cheats only with its build
            if (modCheats != null && !cheatsMerged) env.add(modCheats);   // not beside upstream's own DM_CHEATS, which holds the mods' cheats then (cheatsEnv, ModCheats): the later line won, and the panel listed cheats the host did not run
            String resNote = resPresets.isEmpty() ? null   // the choice in force, for the log: which preset (or Advanced), and the window and scene it gave
                    : "[nxlaunch] resolution " + Prefs.resolutionChoice(this, id) + (Prefs.resPreset(this, id).isEmpty() ? " (nothing chosen: the earlier settings' match or the default)" : "")
                    + ": window " + Prefs.startWindow(this, id) + ", scene " + (sceneName.isEmpty() ? "the game's own palette" : sceneName);
            pinStart();   // Use fast cores (Game settings, Settings)
            skipStart();
            // DM_TEST_CRASH (a test crash, ExitWatch): the test app only
            if (!testApp() && user.removeIf(kv -> kv.startsWith("DM_TEST_CRASH="))) unknownNotes.add("[nxlaunch] DM_TEST_CRASH not taken: the test app only");
            dev.peanuts.play.PlayMode.complete(this, env, user);   // a Local start's mods value from what it runs, its Wi-Fi lock and room beacon; online play's lines when the start goes online (PlayMode)
            env.addAll(user);
            // oe::ExecuteProgram: the launch parameter the program before this one handed over (ProgramSwitchActivity), after the user's lines so that none replaces it
            String oeParam = getIntent().getStringExtra("oe_launch_param");
            if (oeParam != null) env.add("DM_LAUNCH_PARAM=" + oeParam);
            int prevProgram = getIntent().getIntExtra("oe_prev_program", -1);   // oe::GetPreviousProgramIndex (hle_oe.c DM_PREV_PROGRAM)
            if (prevProgram >= 0 && prevProgram < 16) env.add("DM_PREV_PROGRAM=" + prevProgram);
            pruneLaunchParams(getCacheDir(), oeParam);
            dev.peanuts.build.ShaderCapture.environment(this, env);   // isolated silent capture, after user overrides
            for (String k : Readiness.unknownSwitches(user, KNOWN_SWITCHES)) unknownNotes.add(Readiness.unknownLine(k, switchFrom(k, files, id), KNOWN_SWITCHES));
            boolean stretch = false;
            String testCrash = null;
            int picSize = PictureFit.SIZE_MAX;
            float picAspect = 16f / 9f;
            String ctl = null;
            for (String kv : env) {   // the last line wins, as for the host
                if (kv.startsWith("DM_OVERLAY=")) overlayEnv = !kv.substring(11).trim().equals("0");
                if (kv.startsWith("DM_VK_STRETCH=")) stretch = envOn(kv.substring(14));
                if (kv.startsWith("DM_VK_PICTURE_SIZE=")) picSize = PictureFit.size((int) envNum(kv.substring(19)));
                if (kv.startsWith("DM_VK_PICTURE_ASPECT=")) {   // w:h, as the present reads it
                    String[] wh = kv.substring(21).trim().split(":");
                    try { if (wh.length == 2 && Integer.parseInt(wh[0]) > 0 && Integer.parseInt(wh[1]) > 0) picAspect = Integer.parseInt(wh[0]) / (float) Integer.parseInt(wh[1]); } catch (NumberFormatException e) { /* the present ignores it too */ }
                }
                if (kv.startsWith("DM_CTL=")) ctl = kv.substring(7).trim();
                if (kv.startsWith("DM_TEST_CRASH=")) testCrash = kv.substring(14).trim();
            }
            runCtl = ctl == null || ctl.isEmpty() ? null : ctl;
            controls.setAspect(picAspect);
            controls.setPicture(runStretch = stretch, runPictureSize = picSize);
            String[] args = {"nxhost", packDir.getPath()};
            int r = Native.start(args, env.toArray(new String[0]), log.getPath(), files.getPath());
            if (r != 0) throw new IOException("the host did not start (" + r + (r == -1 ? ": a start was already tried in this process" : "") + ")");
            // Rumble (Game settings, Settings) once the host has its environment and the log (Native.start): its DM_RUMBLE / DM_RUMBLE_GAIN are read then, and the
            // setup lines reach the game's log. Pads registered before get their vibrator now
            if (Prefs.rumble(this, id)) { rumble = new Rumble(this); rumble.own(d -> usbPads == null ? null : usbPads.motor(d)); if (!rumble.start()) rumble = null; else for (int p : pads) rumble.route(p); }
            // Whether this game picks its own frame rate (the host's cap status: no rate it can hold), remembered for its Game settings, which then offer no cap.
            // Read once the game has run a while (the host finds the game's limiter after it starts); the in-game panel updates it too
            ui.postDelayed(this::noteOwnRate, 30000);
            hostRunning = true;
            prewarmTick();   // startup shader progress
            if ("java".equals(testCrash)) { Native.note("[RED] DM_TEST_CRASH=java: an exception on the main thread in 10 s"); ExitWatch.testCrash(ui); }   // =native: nxlaunch.c
            if (readinessLine != null) Native.note(readinessLine + (triedAnyway ? "; the player chose Try anyway" : ""));   // the readiness check (readinessHold)
            if (badDriverLine != null) Native.note(badDriverLine);   // a known bad driver build (KnownDrivers)
            Native.note("[nxlaunch] game: " + game + (nupFd >= 0 ? " (.nup used where it is, descriptor " + nupFd + ")" : Nup.isNup(game) ? " (.nup)" : dev.peanuts.build.NspDirect.isDirect(game) ? " (direct NSP/XCI)" : " (folder)") + ", DM_ROMFS " + romfs   // direct NSP/XCI label
                    + ", pack " + packDir);
            Native.note("[nxlaunch] save: " + save + " (" + saveHow + ")" + (saveNote != null ? "; " + saveNote : ""));
            if (cheatNote != null) Native.note(cheatNote);
            // -PnxGenericHost=true loads libnxhost.so (one for every title), not libnxhost_<id>.so
            Native.note("nxnative " + BuildConfig.VERSION_NAME + " (" + BuildConfig.NX_COMMIT + "), host " + (BuildConfig.NX_GENERIC_HOST ? "libnxhost.so" : "libnxhost_" + id + ".so") + "; " + name + " " + id + " version " + pack.version);
            Native.note(dev.peanuts.build.PnkNative.logLine());   // the Rust library's version, or [RED] when the APK lacks it
            Native.note("device " + Build.MANUFACTURER + " " + Build.MODEL + ", Android " + Build.VERSION.RELEASE + " (SDK " + Build.VERSION.SDK_INT + "), " + Build.SUPPORTED_ABIS[0]
                    + "; game " + game + "; pack " + packDir);
            if (envProblem != null) Native.note("[RED] env.txt: " + envProblem);
            if (aocLine != null) Native.note(aocLine);
            for (String n : aocProblems) Native.note(n);
            for (String n : versionNotes(game, pack, id)) Native.note(n);   // game versions, the pack's maker, each DLC's title ID and version (RunVersions)
            String unsignedKit = dev.peanuts.build.Kits.runNote(this, id, packDir);   // a pack built with an unsigned build kit says so in the run log's start lines
            if (unsignedKit != null) Native.note(unsignedKit);
            if (readinessEnv > 0) Native.note("[nxlaunch] readiness check: ran with the game's " + readinessEnv + " environment lines (all but the paths), set before the GPU driver's first device");
            for (String n : unknownNotes) Native.note(n);
            for (String n : quietNotes) Native.note(n);
            { String t = dev.peanuts.smooth.DevView.startToast(this, unknownNotes); if (t != null) android.widget.Toast.makeText(this, t.replace("[RED] ", ""), android.widget.Toast.LENGTH_LONG).show(); }   // Developer view off: a switch nothing reads goes to the log only
            if (!refused.isEmpty()) {
                String msg = "not taken: " + String.join(", ", refused) + ": the launcher sets the game's paths (DM_SAVE, DM_ROMFS, DM_TEMP, DM_ROOT, DM_AOC_DIR, HOME) and online play's keys (PN_ONLINE*, PN_NEXTENDO_*)"   // online play's keys (OnlineEnv)
                        + (testApp() ? "; DM_SAVE is taken from env-<title ID>.txt only" : "");
                Native.note("[RED] env: " + msg);
                if (!dev.peanuts.smooth.DevView.plain(this)) android.widget.Toast.makeText(this, "Environment lines " + msg, android.widget.Toast.LENGTH_LONG).show();   // Developer view off: the log only
            }
            if (testSave != null) Native.note("[nxlaunch] test app: DM_SAVE from env-" + id + ".txt: " + testSave);
            Native.note("frame generation: " + (Lsfg.on(this, id) ? "on, " + Lsfg.backendOf(this, id) : "off") + "; " + Lsfg.note);
            Native.note(gpuNote + " (picked in the launcher; a DM_VK_DRIVER line in env.txt wins, the host's [vk] driver line says which ran)");
            Native.note(Recommend.logLine(Prefs.recStates(this, id)));   // each recommended setting with its value and source (yours / recommended / default); env.txt lines come later and win
            if (resNote != null) Native.note(resNote);
            if (shapeNote != null) Native.note(shapeNote);
            if (langNote != null) Native.note(langNote);   // #639
            for (String n : advNotes) Native.note(n);
            if (sceneNote != null) Native.note(sceneNote);
            input = Native.hasInput();
            started = true;
            hostSetup();
            overlay.setText(name + ": starting. Log: " + log);
            ui.postDelayed(this::tail, 500);
            ui.postDelayed(this::fpsTick, 500);
        } catch (IOException | RuntimeException e) {
            fail(String.valueOf(e.getMessage()));
        }
    }

    /** Native.start returned 0 in this process: the game runs (until the process ends), and a new screen attaches to it instead of starting it */
    private static boolean hostRunning;
    /** The run's DM_VK_STRETCH (Game settings › Display, the in-game panel) and DM_VK_PICTURE_SIZE, as the host has them now, for a screen that attaches to the running game */
    private static boolean runStretch;
    private static int runPictureSize = PictureFit.SIZE_MAX;
    /** The run's live control file (DM_CTL), null when an env line turned it off: the in-game panel's changes then apply at the next start */
    private static String runCtl;
    /** A numeric switch's value as the host reads it: a number other than 0 is on */
    static boolean envOn(String v) { return envNum(v) != 0; }
    static double envNum(String v) { try { return Double.parseDouble(v.trim()); } catch (NumberFormatException e) { return 0; } }

    /** Whether the running game takes live switches (DM_CTL): the in-game panel says "applies at the next start" otherwise */
    boolean live() { return hostRunning && runCtl != null; }
    boolean runStretch() { return runStretch; }
    private static boolean runFill;   // this run started with Display > Fill (the screen's own shape asked of the game), for the in-game panel's restart line
    boolean runFill() { return runFill; }
    int runPictureSize() { return runPictureSize; }

    /**
     * The in-game panel's Picture rows: Fit / Stretch and the picture size, kept for this game's next start and sent to the running game as live control lines
     * (DM_CTL, read within 100 ms and applied at the next present: vka_present.c), while the touch mapping takes the same rectangle at once (PictureFit.rect).
     * Without a live control file only the next start changes.
     */
    void picture(boolean stretch, int sizePct) {
        String id = titleId();
        int sz = PictureFit.size(sizePct);
        Prefs.stretch(this, id, stretch);
        Prefs.pictureSize(this, id, sz);
        if (!live()) return;
        try (java.io.FileWriter w = new java.io.FileWriter(runCtl, true)) {
            w.write("env DM_VK_STRETCH=" + (stretch ? 1 : 0) + "\nenv DM_VK_PICTURE_SIZE=" + sz + "\n");
        } catch (IOException e) { Native.note("[RED] picture: the setting could not be sent to the game (" + e.getMessage() + "); it applies at the next start"); return; }
        if (stretch != runStretch || sz != runPictureSize) Native.note("picture: " + (stretch ? "stretched" : "fitted") + " at " + sz + " % (the in-game panel)");
        runStretch = stretch; runPictureSize = sz;
        controls.setPicture(stretch, sz);
    }

    /** A picture of the game alone into Pictures/Peanuts (the on-screen Capture, the in-game menu's Peanuts tab); told (or null): whether it was saved, on the UI thread */
    void capture(java.util.function.Consumer<Boolean> told) {
        GameCapture.take(this, gameSurface, controls.pictureRect(),
                "Peanuts " + titleId() + " " + new java.text.SimpleDateFormat("yyyyMMdd-HHmmss", java.util.Locale.ROOT).format(new java.util.Date()), told);
    }

    /** The game's picture as it shows now, small, for the in-game menu's dialogs (dev.peanuts.ingame.Pop.picture); null when it cannot be read */
    void look(int side, java.util.function.Consumer<android.graphics.Bitmap> to) { GameCapture.look(gameSurface, controls.pictureRect(), side, to); }

    /**
     * The in-game panel's Rumble: kept for this game (the same setting as Game settings › Rumble) and applied at once. Off mutes the listener (the host's listener is
     * set once a process: Native.setRumbleListener), on unmutes it, or starts it when the game started with rumble off
     */
    void rumble(boolean on) {
        Prefs.rumble(this, titleId(), on);
        if (!started) return;
        if (rumble == null && on) {
            Rumble r = new Rumble(this);
            if (r.start()) { rumble = r; for (int p : pads) r.route(p); }
        }
        if (rumble != null) { rumble.mute(!on); Native.note("rumble: " + (on ? "on" : "off") + " (the in-game panel)"); }
    }

    /** The in-game panel's Player 1 choice: the gamepads connected, the one on player 1 (null: none) */
    java.util.List<PadOrder.Pad> gamepads() { return order != null ? order.known() : java.util.Collections.emptyList(); }
    PadOrder.Pad playerOne() { return order != null ? order.first() : null; }
    /** Player 1: this device from now on and at later starts (a descriptor; "" = automatic, PadOrder) */
    void choosePlayerOne(String key) {
        Prefs.padFirst(this, key);
        if (order == null) return;
        order.choose(key);
        PadOrder.Pad one = order.first();
        Native.note("input: player 1 " + (key.isEmpty() ? "automatic" : "chosen") + " (the in-game panel): " + (one != null ? one.name : "no gamepad"));
    }

    /** The in-game panel's Button mapping shortcut: this game as Game settings sees it */
    Game game() {
        android.content.Intent i = getIntent();
        return new Game(titleId(), String.valueOf(i.getStringExtra("name")), String.valueOf(i.getStringExtra("game")), String.valueOf(i.getStringExtra("pack")));
    }

    /**
     * This screen takes over the running game's window (the activity was created again while the game runs). Nothing of start() runs: the save is locked and in use
     * by the host (its recovery must not run beside the host's commits), the DLC links and the log are the first screen's
     */
    private void attach() {
        Native.note("the game's screen opened again; the running game carries on");
        log = null;   // the run's log is the first screen's; this one shows no log
        overlay.setVisibility(View.GONE);
        input = Native.hasInput();
        started = true;
        controls.setPicture(runStretch, runPictureSize);
        hostSetup();
        prewarmTick();   // restore the progress cover after recreation
        // The host is still stopped (the screen that went sent onStop; nothing runs before onStart). It stays paused when it was (the in-game panel's Pause, or a return
        // not yet continued), and is paused when pause-on-return is on, as a return from the background is: the overlay shows whenever the host is paused, a tap continues
        int hostPaused = Native.paused();
        if (hostPaused < 0) Native.lifecycle(5);   // a host without nxhost_paused: its pause is not known, so it is continued and paused again by the setting alone
        // Pause-on-return only after a real trip to the background: a screen recreated while it showed (a wallpaper colour or theme change) does not pause the game
        if (hostPaused == 1 || hostInBackground && Prefs.pauseOnReturn(this, titleId()) && !dev.peanuts.local.LocalStart.active()) { paused = true; Native.lifecycle(4); pausedView.setVisibility(View.VISIBLE); }   // not in a local room (LocalStart)
        ui.postDelayed(this::fpsTick, 500);
        pinStart();
        skipStart();
    }

    /** The game's screen was stopped (the game in the background) and not started again; a stop for a configuration change is no trip to the background */
    private static boolean hostInBackground;

    /**
     * A start that cannot go on: the reason, then the activity and its process end, as Stop does. A failed start must not leave an idle :game process: it would hold
     * this game's host (the next Play of another game would land in it, Native.load) and the save's lock
     */
    private void fail(String why) {
        if (dev.peanuts.build.ShaderCapture.active(this)) { dev.peanuts.build.ShaderCapture.failure(this, why); end(); return; }   // Build owns preparation errors
        new dev.peanuts.ui.Sheet(this).setTitle("Cannot start " + getIntent().getStringExtra("name")).setMessage(why)
                .setPositiveButton("OK", (d, w) -> end()).setCancelable(false).show();
    }

    private void end() {
        ExitWatch.stopped();
        backToFrontend();
        finish();
        // On its own handler: onDestroy clears ui's callbacks
        new Handler(Looper.getMainLooper()).postDelayed(() -> android.os.Process.killProcess(android.os.Process.myPid()), 300);
    }

    /** A game a frontend started (FrontendLaunch): the app's task goes behind the frontend, so its stop shows the frontend, not Home */
    void backToFrontend() { if (getIntent().getBooleanExtra("frontend", false)) moveTaskToBack(true); }

    /**
     * The screen goes (Stop, or Android recreating the activity while the game runs, which then attaches a new one): what hostSetup registered is let go, and the
     * overlay and log loops stop, so a screen created again does not double them (two deviceAdded per pad, two route resets per change) or keep this one alive.
     * The game itself is left as it is: onStop has suspended it
     */
    @Override protected void onDestroy() {
        dev.peanuts.ui.GameControls.clear(controlsHost);   // no game, no controls on the stats page (unless a newer screen of the game set its own)
        dev.peanuts.ctl.GameLink.unregister(this, peanutsCtl);
        peanutsCtl = null;
        runningDisplayMode.clear(this);   // release this game window's display request
        rotationWatch.pause();   // #811 (onPause did it already; a destroy without one keeps no listener)
        dev.peanuts.companion.Companion.stop();
        dev.peanuts.launch.PlayTime.flush(this);   // total play time, what is still in memory
        if (isFinishing()) dev.peanuts.online.OnlineBeat.end(this);   // the online start's end to Nextendo
        TextInput.gone(this);
        UserPicker.gone(this);
        CtrlScreen.gone(this);
        ui.removeCallbacksAndMessages(null);
        if (rumble != null) rumble.stopAll();
        if (padMotion != null) { padMotion.release(); padMotion = null; }
        if (inputManager != null) inputManager.unregisterInputDeviceListener(this);
        if (usbPads != null) { usbPads.stop(); usbPads = null; }
        if (audio != null) {
            if (focus != null) audio.abandonAudioFocusRequest(focus);
            if (audioMode != null) { audio.removeOnModeChangedListener(audioMode); audioMode = null; }   // Play with other apps' sound
            if (route != null) { audio.unregisterAudioDeviceCallback(route); route = null; }
        }
        if (activeInstance == this) activeInstance = null;
        super.onDestroy();
    }

    /** Play on another game while this one runs reaches this activity (singleTask, the same :game process): this game stays, and the user is told to stop it first */
    @Override protected void onNewIntent(android.content.Intent i) {
        super.onNewIntent(i);
        String want = i.getStringExtra("title_id"), have = getIntent().getStringExtra("title_id");
        if (want == null || want.equals(have)) return;
        new dev.peanuts.ui.Sheet(this).setTitle(getIntent().getStringExtra("name") + " is running")
                .setMessage("Stop it first (the in-game panel › Stop the game), then start " + i.getStringExtra("name") + ". One game runs at a time.")
                .setPositiveButton("OK", null).show();
    }

    // ---- The save's lock (SaveStore.Lock on <save>.lock): taken before the save is recovered and kept while this process lives, so a backup or restore of this save
    // never runs beside the game (SaveUi asks SaveStore.inUse); the process ending releases it ----
    /** Launch parameter files of earlier switches (oe-launch-*.bin in the cache), except the one this start reads; a file younger than 30 s may be a start's still on its way */
    private static void pruneLaunchParams(File cacheDir, String keep) {
        File[] list = cacheDir == null ? null : cacheDir.listFiles((d, name) -> name.startsWith("oe-launch-") && name.endsWith(".bin"));
        if (list == null) return;
        long cutoff = System.currentTimeMillis() - 30_000L;
        for (File f : list) if (!f.getAbsolutePath().equals(keep) && f.lastModified() < cutoff && !f.delete()) android.util.Log.w("nxnative", "cannot delete " + f);
    }

    /**
     * oe::ExecuteProgram(index, param) from nxlaunch.c (exec_program_cb, a plain host thread; the host stopped audio and graphics): the launch parameter goes into a
     * cache file, the save lock is released and ProgramSwitchActivity starts on this screen's display, which waits for this process to end and starts program index.
     * true once it is started and this screen finishes (the host then exits); false leaves the game running: no game screen, a shader capture, a Local Play room
     */
    static boolean executeProgram(int index, byte[] param) {
        final GameActivity a = activeInstance;
        if (a == null || a.isFinishing() || dev.peanuts.build.ShaderCapture.active(a) || dev.peanuts.local.LocalStart.active()) return false;
        String paramPath = null;
        if (param != null && param.length > 0) {
            File dst = new File(a.getCacheDir(), "oe-launch-" + android.os.Process.myPid() + "-" + execSeq.incrementAndGet() + ".bin"), tmp = new File(dst.getPath() + ".tmp");
            try (java.io.FileOutputStream out = new java.io.FileOutputStream(tmp)) { out.write(param); out.getFD().sync(); }
            catch (IOException e) { android.util.Log.w("nxnative", "ExecuteProgram: cannot write the launch parameter", e); return false; }
            if (!tmp.renameTo(dst)) { android.util.Log.w("nxnative", "ExecuteProgram: cannot rename " + tmp); return false; }
            paramPath = dst.getPath();
        }
        final String paramFile = paramPath;
        final java.util.concurrent.CountDownLatch done = new java.util.concurrent.CountDownLatch(1);
        final java.util.concurrent.atomic.AtomicInteger step = new java.util.concurrent.atomic.AtomicInteger();   // 0 waiting, 1 running, 2 too late (refused), 3 taken
        a.ui.post(() -> {
            try {
                if (!step.compareAndSet(0, 1) || activeInstance != a || a.isFinishing()) return;
                ExitWatch.stopped();
                dev.peanuts.launch.PlayTime.flush(a);
                dev.peanuts.companion.Companion.stop();
                synchronized (GameActivity.class) {
                    if (saveLock != null) { try { saveLock.close(); } catch (Exception ignored) { /* the process ends: the lock goes with it */ } saveLock = null; saveLocked = null; }
                }
                android.content.Intent cur = a.getIntent();
                String card = cur.getStringExtra("peanuts_list_id");
                int display = a.getDisplay() != null ? a.getDisplay().getDisplayId() : android.view.Display.DEFAULT_DISPLAY;
                android.content.Intent sw = new android.content.Intent(a, ProgramSwitchActivity.class)
                        .putExtra("old_pid", android.os.Process.myPid())
                        .putExtra("card_id", card == null || card.isEmpty() ? cur.getStringExtra("title_id") : card)
                        .putExtra("game", cur.getStringExtra("game"))
                        .putExtra("to_program", index)
                        .putExtra("from_program", (int) (Long.parseUnsignedLong(cur.getStringExtra("title_id"), 16) & 0xF))   // DM_PREV_PROGRAM of the next program
                        .putExtra("display_id", display);
                if (paramFile != null) sw.putExtra("param_file", paramFile);
                for (String k : new String[] {"no_pause", "show_when_locked"}) if (cur.getBooleanExtra(k, false)) sw.putExtra(k, true);
                String who = cur.getStringExtra(dev.peanuts.users.WhoPlays.EXTRA);
                if (who != null) sw.putExtra(dev.peanuts.users.WhoPlays.EXTRA, who);   // the same player: the next program opens the same user's save
                if (display == android.view.Display.DEFAULT_DISPLAY || !dev.peanuts.screens.Screens.startOn(a, sw, display)) a.startActivity(sw);
                a.finish();
                a.overridePendingTransition(0, 0);
                step.set(3);
            } finally {
                done.countDown();
            }
        });
        try { done.await(3, java.util.concurrent.TimeUnit.SECONDS); } catch (InterruptedException ignored) { Thread.currentThread().interrupt(); }
        if (step.compareAndSet(0, 2)) return false;   // the screen's thread never ran it: refused, and it will not run later
        try { done.await(); } catch (InterruptedException ignored) { Thread.currentThread().interrupt(); }   // running: its answer, however late
        return step.get() == 3;
    }

    private static SaveStore.Lock saveLock;
    private static File saveLocked;
    static File runSave() { return saveLocked; }   // the save this game runs on, for the game menu's Back up the save (InGamePanel)

    private static synchronized void holdLock(File save) throws IOException {
        if (saveLock != null && SaveStore.same(saveLocked, save)) return;   // this process holds it already (the game's screen opened again)
        SaveStore.Lock l = SaveStore.tryLock(save);
        if (l == null) throw new IOException("The save " + save + " is in use: a backup or restore of it is working. Try again when it is done.");
        if (saveLock != null) saveLock.close();
        saveLock = l;
        saveLocked = save;
    }

    /** Environment keys only the launcher sets: a line of env.txt, env-<id>.txt or the game's own lines that names one is refused (DM_SAVE: see allowSave) */
    static final java.util.Set<String> PROTECTED = new java.util.HashSet<>(java.util.Arrays.asList("DM_SAVE", "DM_ROMFS", "DM_TEMP", "DM_ROOT", "DM_AOC_DIR", "DM_GUEST_VULKAN", "HOME"));   // DM_GUEST_VULKAN is profile-selected.
    private final List<String> refused = new ArrayList<>();
    private String testSave;   // DM_SAVE from env-<id>.txt in the test app: a test run's own save folder (a copied seed), never the user's

    /** lines without the protected keys; each one refused is noted (refused). allowSave: DM_SAVE may stay (the test app's files, which only adb writes) */
    private List<String> guard(List<String> lines, String from, boolean allowSave) {
        List<String> out = new ArrayList<>();
        for (String kv : lines) {
            String k = kv.substring(0, kv.indexOf('=')).trim();
            if (k.equals("DM_SAVE") && allowSave) { testSave = kv.substring(kv.indexOf('=') + 1).trim(); continue; }   // taken as the save folder (locked, recovered) below
            if (PROTECTED.contains(k) || dev.peanuts.online.OnlineEnv.launcherOnly(k)) { refused.add(k + " (" + from + ")"); continue; }   // online play's keys are the launcher's alone (OnlineEnv)
            out.add(kv);
        }
        return out;
    }

    static boolean testApp() { return true; }   // NX_PLAY was false in every Peanuts build, the release too; Banana Native's play app (-PnxPlay) is gone

    private static File mkdirs(File d) throws IOException {
        if (!d.isDirectory() && !d.mkdirs()) throw new IOException("cannot create " + d);
        return d;
    }

    /**
     * DM_AOC_DIR/<index> → each DLC's RomFS folder in the game folder, or DM_AOC_DIR/<index>.nup → the .nup (hle_fs.c aoc_dir; Pack.aocLinks), as symbolic links in
     * app storage. A .nup used where it is (nupFd ≥ 0): the link's target is fd:<n>/<name>, which the host reads with readlink (nothing is at that path).
     * A link that cannot be made, or a pack.tsv aoc row whose DLC the game's folder or .nup has not got (Pack.aocLinks skipped), is a [RED] line in the run's
     * log (aocProblems): the game runs without that DLC
     */
    private File aocLinks(File dir, File game, Pack pack, int nupFd) {
        List<String> skipped = new ArrayList<>();
        Map<String, String> links = pack.aocLinks(game, skipped);
        for (String p : skipped) aocProblems.add("[RED] [nxlaunch] DLC: " + p);
        for (String p : Pack.makeAocLinks(dir, links, t -> nupFd >= 0 ? PickedPath.forHost(t, game, nupFd) : t, (target, path) -> {
            try { Os.symlink(target, path); } catch (ErrnoException e) { throw new IOException(android.system.OsConstants.errnoName(e.errno) + " (" + e.getMessage() + ")"); }
        })) aocProblems.add("[RED] [nxlaunch] DLC: " + p);
        aocLine = "[nxlaunch] DLC: " + links.size() + " link" + (links.size() == 1 ? "" : "s") + " in DM_AOC_DIR " + dir + (links.isEmpty() ? "" : " " + links.keySet());
        aocMap = links;   // versionNotes says which DLC file each link gave the game
        return dir;
    }
    private final List<String> aocProblems = new ArrayList<>();
    private String aocLine;
    private Map<String, String> aocMap = new java.util.LinkedHashMap<>();   // the last aocLinks' links, link name → target

    /**
     * the run log's version lines (RunVersions): the game file's versions and the one the pack runs, the pack's version / build / maker, and each DLC
     * the game's files hold with its title ID, version and name, and whether it was given to the game. A file that cannot be read gives fewer lines, never an error
     */
    private List<String> versionNotes(File game, Pack pack, String id) {
        List<String> out = new ArrayList<>();
        try {
            Profile prof = Profile.of(id);
            java.util.function.LongFunction<String> label = v -> DumpLayout.versionLabel(prof, v);
            out.add(RunVersions.game(DumpLayout.versions(game), pack.gameVersion(game), label));
            out.add(RunVersions.pack(pack.version, label, pack.builds, pack.madeBy, pack.packer, BuildConfig.VERSION_NAME));
            List<RunVersions.Dlc> found = new ArrayList<>();
            if (Nup.isNup(game)) {
                List<File> files = new ArrayList<>();
                files.add(game.getAbsoluteFile());
                for (Nup c : Nup.companions(game)) if (!files.contains(c.file.getAbsoluteFile())) files.add(c.file.getAbsoluteFile());
                for (String t : aocMap.values()) { File f = new File(t).getAbsoluteFile(); if (Nup.isNup(f) && !files.contains(f)) files.add(f); }
                for (File f : files) {
                    Nup n;
                    try { n = Nup.open(f); } catch (IOException e) { continue; }
                    for (Nup.Pkg p : n.of(Nup.ADDON)) {
                        if (p.romfsDir == Nup.NONE) continue;
                        String name = null;
                        try { byte[] m = n.metaBlock(p); if (m != null) name = Nup.Meta.parse(m).title; } catch (IOException | RuntimeException e) { /* no name */ }
                        found.add(new RunVersions.Dlc(p.titleId, p.version, name, f.getName()));
                    }
                }
            } else {
                java.util.Set<String> seen = new java.util.HashSet<>();
                for (String rel : pack.aoc.values()) {
                    RunVersions.Dlc d = RunVersions.fromRow(rel);
                    if (d != null && new File(game, rel).isDirectory()) { found.add(d); seen.add(RunVersions.hex(d.titleId)); }
                }
                File[] dlc = new File(game, "dlc").listFiles(File::isDirectory);   // DLC folders the pack has no row for
                if (dlc != null) for (File d : dlc) {
                    if (!d.getName().matches("[0-9A-Fa-f]{16}") || seen.contains(d.getName().toUpperCase(java.util.Locale.ROOT))) continue;
                    long v = -1;
                    String[] vs = d.list();
                    if (vs != null) for (String x : vs) if (x.matches("\\d+")) v = Math.max(v, Long.parseLong(x));
                    found.add(new RunVersions.Dlc(Long.parseUnsignedLong(d.getName(), 16), v, null, "dlc/" + d.getName() + (v >= 0 ? "/" + v : "")));
                }
            }
            out.addAll(RunVersions.dlc(found, aocMap, pack.aoc.keySet()));
        } catch (RuntimeException e) {
            out.add("[nxlaunch] versions: not all read (" + e + ")");
        }
        return out;
    }

    // A file `adb shell` writes here belongs to the shell user with mode 0660 and group ext_data_rw, which the app is not in: it exists but cannot be read
    // (TESTING.md, Diagnostic switches: chmod 666 after writing it). The run goes on without the switches and the log says why
    private String envProblem;
    private List<String> userEnv(File f) {
        if (!f.exists()) return new ArrayList<>();
        try {
            return envLines(new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8));
        } catch (IOException | SecurityException e) {
            envProblem = f + " exists but cannot be read (" + e + "): no switches from it this run; after writing it with adb, chmod 666 it";
            return new ArrayList<>();
        }
    }

    /** KEY=VALUE lines; blank lines and # comments skipped */
    static List<String> envLines(String text) {
        List<String> out = new ArrayList<>();
        for (String l : text.split("\n")) {
            l = l.trim();
            if (!l.isEmpty() && !l.startsWith("#") && l.indexOf('=') > 0) out.add(l);
        }
        return out;
    }

    /** The newest KEEP_LOGS logs of this game are kept (each game's logs are <title ID>-<time>.log: one game's runs never push another's out) */
    private void pruneLogs(String id) {
        File[] logs = LogProvider.dir(this).listFiles((d, n) -> n.startsWith(id + "-") && n.endsWith(".log"));
        if (logs == null || logs.length < KEEP_LOGS) return;
        Arrays.sort(logs, Comparator.comparingLong(File::lastModified));
        for (int i = 0; i <= logs.length - KEEP_LOGS; i++) { logs[i].delete(); ExitWatch.digestOf(logs[i]).delete(); }   // and its digest (the notice's), if any
    }

    /** The last lines of the log over the surface, once a second: until the game's first frame, then only with the setting on (TouchControls.showLog), or after a crash */
    private boolean drawing, failed;
    private long tailSeen;   // the log length at the last look (tail)
    private void tail() {
        if (log == null) return;
        if (stopped || paused) { ui.postDelayed(this::tail, 2000); return; }   // the log does not move while the game is suspended
        try (RandomAccessFile r = new RandomAccessFile(log, "r")) {
            long n = r.length(), from = Math.max(0, n - 2048);
            byte[] b = new byte[(int) (n - from)];
            r.seek(from);
            r.readFully(b);
            String text = new String(b, StandardCharsets.UTF_8);
            // look for the first-frame lines in everything written since the last look, not only the last 2 KB shown: a game whose long stats lines follow them
            // within the second (Ys X: Nordics) kept the log over the picture for the whole run
            if (!drawing && tailSeen < from) {
                long s0 = Math.max(tailSeen, from - (1 << 18)); byte[] m = new byte[(int) (from - s0)]; r.seek(s0); r.readFully(m);
                String more = new String(m, StandardCharsets.UTF_8);
                if (more.contains("[nvn] frame ") || more.contains("[longframe]") || more.contains("window frame rate") || more.contains("[vk] fps: ")) drawing = true;   // [vk] fps: a guest Vulkan game logs no NVN line
            }
            tailSeen = n;

            if (text.contains("[nvn] frame ") || text.contains("[longframe]") || text.contains("window frame rate") || text.contains("[vk] fps: ")) drawing = true;   // the host logs these once frames are presented   // [vk] fps: counted at each present (vka_fps.c), also a guest Vulkan game's
            if (LogDigest.runFailed(text, from > 0)) failed = true;   // not a game's own "[game] … FATAL" line (LogDigest.runFailed)
            overlay.setVisibility(!drawing || failed || TouchControls.showLog(this) ? View.VISIBLE : View.GONE);
            dev.peanuts.ui.StartCover.tail(this, overlay, drawing, failed, TouchControls.showLog(this));   // the start screen goes at the first frame, a failure shows its card
            String[] lines = text.split("\n");
            StringBuilder s = new StringBuilder();
            for (int i = Math.max(from > 0 ? 1 : 0, lines.length - 8); i < lines.length; i++) s.append(lines[i]).append('\n');
            overlay.setText(s.toString().trim());
        } catch (IOException ignored) { /* next time */ }
        ui.postDelayed(this::tail, dev.peanuts.ui.StartCover.next(1000));   // every 250 ms while the start screen waits for the first frame
    }

    // ---- The host's side of the Activity: input devices, audio focus and route, motion, lifecycle ----
    private void hostSetup() {
        presentationDeadlineUpdate();   // publish the initial display deadline once the host is ready
        inputManager = (InputManager) getSystemService(Context.INPUT_SERVICE);
        inputManager.registerInputDeviceListener(this, ui);
        padMotion = new PadMotion();
        order = new PadOrder(new PadOrder.Host() {
            @Override public int add(PadOrder.Pad p) { padSetup(p.id); int pl = Native.deviceAdded(p.id, p.name, false); if (pl >= 0) padConnected(p.id); return pl; }
            @Override public int first(PadOrder.Pad p) {
                int pl = Native.deviceFirst(p.id, p.name);
                if (pl == 0 && rumble != null) rumble.reroute(pads);   // two players traded devices: each gets its device's vibrator
                return pl;
            }
            @Override public int player(int id) { return Native.devicePlayer(id); }
            @Override public void release(int id) { Native.deviceRemoved(id); Native.note("input: device " + id + " lets its player go: the game is on a TV or monitor with a controller"); }
        }, Prefs.padFirst(this), onTv());
        rotationWatch.displaysChanged = () -> { if (order != null) order.tv(onTv()); };   // docking, a TV or monitor connected or gone
        ui.postDelayed(padPlayers, 1000);
        java.util.List<PadOrder.Pad> now = new java.util.ArrayList<>();
        for (int id : inputManager.getInputDeviceIds()) { InputDevice d = InputDevice.getDevice(id); if (gamepadLike(d)) now.add(pad(d)); }
        order.start(now);   // best first: an external controller is player 1 before a phone's own gamepad-like device (PadOrder)
        usbPads = new UsbPad(this, ui, new UsbPad.Host() {   // after the order: a USB controller connected now joins as one plugged in during the game
            @Override public void connected(PadOrder.Pad p) { if (order != null) order.connected(p); }
            @Override public void key(KeyEvent e) { if (dev.peanuts.ingame.Pop.showing()) dev.peanuts.ingame.Pop.feed(e); else dispatchKeyEvent(e); }
            @Override public void motion(MotionEvent e) { if (dev.peanuts.ingame.Pop.showing()) dev.peanuts.ingame.Pop.feed(e); else dispatchGenericMotionEvent(e); }
            @Override public void gone(int id) { onInputDeviceRemoved(id); }
        });
        usbPads.start();
        if (resumedNow) { Native.lifecycle(3); rotationWatch.resume(); } else rotationWatch.now();   // resumed before the start, onResume did not follow the turns (#811) or set host g_resumed
        if (resumedNow && !paused) { Native.motionStart(); padMotion.resume(); }   // the screen was resumed before the game started (onResume then did nothing): the sensors start here
        audio = (AudioManager) getSystemService(Context.AUDIO_SERVICE);
        // Settings › App › Extras › Play with other apps' sound (PeanutsPrefs.mixAudio, off by default; #819). On: no audio focus, so the game plays
        // beside a video in picture-in-picture or music, and only a phone call interrupts it, through the audio mode (AudioFocus.interrupts), which also ends an
        // interruption the screen that went saw once the call is over. Off: the focus request below, as before
        if (dev.peanuts.PeanutsPrefs.mixAudio(this)) {
            audioMode = m -> Native.audioInterrupt(AudioFocus.interrupts(m));
            audio.addOnModeChangedListener(getMainExecutor(), audioMode);
            Native.audioInterrupt(AudioFocus.interrupts(audio.getMode()));
            Native.note("audio: playing with other apps' sound, no audio focus (Settings › App › Extras)");
        } else {
            focus = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                    .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_GAME).setContentType(AudioAttributes.CONTENT_TYPE_UNKNOWN).build())
                    .setOnAudioFocusChangeListener(f -> Native.audioInterrupt(focusState.changed(f)), ui)
                    .build();
            // Granted at once calls no listener: an interruption the screen that went saw (a call while in the background) is over for this one
            if (requestFocus()) Native.audioInterrupt(false);
            else Native.note("audio focus not granted at start");
        }

        // The callback first reports the devices already there: only later changes reopen the streams
        route = new AudioDeviceCallback() {
            @Override public void onAudioDevicesAdded(AudioDeviceInfo[] d) { if (routeReady) Native.audioRouteChanged(); }
            @Override public void onAudioDevicesRemoved(AudioDeviceInfo[] d) { if (routeReady) Native.audioRouteChanged(); }
        };
        // Off the UI thread: the call lists the audio ports in system_server and can take seconds (issue 251: ANR in AudioSystem.listAudioPatches)
        final AudioDeviceCallback cb = route;
        Thread rt = new Thread(() -> {
            audio.registerAudioDeviceCallback(cb, ui);
            if (route != cb) audio.unregisterAudioDeviceCallback(cb);   // the screen went meanwhile
            else ui.post(() -> routeReady = true);
        }, "audio-route");
        rt.start();
    }

    // ---- Paused: the game suspended while its screen shows (nxhost_lifecycle 4 / 5); on its return from the background with pause-on-return on (the game's setting, on by
    // default), and by the in-game panel's Pause. The host keeps it suspended (clock, graphics, guest threads, audio, focus Background) until unpause() ----
    private boolean paused, stopped;
    private TextView pausedView;

    // the second screen's stats page sets the console mode and the frame rate cap (dev.peanuts.ui.GameControls), with the same calls as
    // SidePanel's Console mode and Frame rate cap rows
    /** the rates the host holds now (Native.fpsCapStatus' second), as SidePanel.refresh takes them: none in a build without a cap, -1 (not known: the last run's,
     *  or the profile's) until the game presents (its main is not known before) */
    /** whether the thermal cap holds rates above 30 at 30 now (Native.fpsCapStatus' fifth; a profile's thermal_cap) */
    static boolean heldForHeat() {
        try { String[] f = Native.fpsCapStatus().split(" "); return f.length > 4 && f[4].equals("1"); } catch (RuntimeException e) { return false; }
    }
    static int liveRates() {
        try {
            String[] f = Native.fpsCapStatus().split(" ");
            return Integer.parseInt(f[0]) < 0 ? 0 : Integer.parseInt(f[2]) > 0 ? Integer.parseInt(f[1]) : -1;
        } catch (RuntimeException e) { return -1; }
    }
    private dev.peanuts.ui.GameControls.Host peanutsControls() {
        GameActivity act = this;
        return new dev.peanuts.ui.GameControls.Host() {
            @Override public int consoleMode() { return ScreenMode.fixed(titleId()) != null ? -1 : ScreenMode.mode(act, titleId()); }
            @Override public boolean consoleMode(int m) {
                if (ScreenMode.fixed(titleId()) != null) return false;
                ScreenMode.set(act, titleId(), m);
                if (Native.graphicsModeSet(-1, 1 - m)) return true;
                Native.note("Console mode: this host cannot change it while the game runs; it applies at the next start");
                return false;
            }
            @Override public int[] caps() { return Prefs.limited(titleId()) ? FrameRateCaps.menu() : FrameRateCaps.targetMenu(); }
            @Override public String capLabel(int v) {   // short, for a button: paceLabel without its "(experimental)", which capNote says once
                if (Prefs.limited(titleId())) return v == FrameRateCaps.GAME_OWNED ? "Game owned" : (v <= 0 ? 60 : v) + " fps";
                return v == 0 ? "Game owned" : v + " fps";
            }
            // the caps the in-game panel enables (Prefs.offeredCaps: the frame limits this display shows, else the rates the host holds now): every cap was
            // offered here before, 90 and 120 refused by the host and 45 and 40 read back as 30 (fps cap audit, 2026-11-24)
            @Override public boolean capOffered(int v) { return FrameRateCaps.contains(Prefs.offeredCaps(act, titleId(), liveRates()), v); }
            @Override public String capWhy(int v) {   // why a cap the game has is greyed here (adb's answer)
                return Prefs.limited(titleId()) && FrameRateCaps.contains(Prefs.paceCaps(titleId()), v) && !capOffered(v) ? Prefs.screenNote(act, titleId()) : null;
            }
            @Override public int cap() {
                if (Prefs.limited(titleId())) return Prefs.paceCap(act, titleId());
                if (Prefs.ownRate(act, titleId())) return 0;
                int live = Integer.parseInt(Native.fpsCapStatus().split(" ")[0]);
                int cur = live >= 0 ? live : Prefs.fpsCap(act, titleId());
                return cur < 0 ? 0 : cur;
            }
            @Override public void cap(int v) {
                Prefs.fpsCap(act, titleId(), v);
                noteCapPick(v);
                if (!Prefs.limited(titleId())) { Native.fpsCapSet(v); return; }
                holdNow(v);
            }
            @Override public int capRunning() {   // SidePanel.refresh's restart test: a pick that needs a restart leaves the start's cap running
                int v = cap();
                if (!Prefs.limited(titleId())) return v;
                boolean pending = fpsRestartRequired(v) || (v == FrameRateCaps.GAME_OWNED) != gameOwnedAtStart();
                if (!pending) return onScreen(v);   // a stored 120 on a 60 Hz display runs at 60
                // the limit the host holds now (fpsCapStatus' fourth: a pick applied live since the start), else the start's
                String[] f = Native.fpsCapStatus().split(" ");
                int held = f.length > 3 ? Integer.parseInt(f[3]) : 0;
                return held > 0 ? held : fpsModeAtStart;
            }
            @Override public int capRate(int v) {
                if (Prefs.limited(titleId())) return v == FrameRateCaps.GAME_OWNED ? 0 : v <= 0 ? 60 : v;
                return Math.max(v, 0);
            }
            @Override public boolean heldForHeat() { return GameActivity.heldForHeat(); }
            @Override public String frameGen() {   // the stats page's frame generation pill and pop-up, the in-game panel's settings (Lsfg)
                if (!BuildConfig.NX_LSFG) return null;
                if (!BuildConfig.NX_ZEROFG && !Lsfg.privateCopy(act).isFile()) return null;   // a build with LSFG alone and no Lossless.dll: nothing can run
                boolean on = Lsfg.on(act, titleId());
                return FrameGenChoice.pill(on, on ? Native.frameGenBackend() : null, Lsfg.target(act), Lsfg.multiplier(act));   // "ZeroFG 2\u00D7": the generator the host runs
            }
            @Override public float frameGenShown() { float[] r = new float[6]; return Native.fps(r) && r[3] == 1 ? r[1] : Float.NaN; }
            @Override public Runnable frameGenRows(LinearLayout box) {
                TextView st = Lsfg.rows(act, box, frameGenNow(), titleId(), () -> Lsfg.push(act, titleId()));
                return st == null ? null : () -> st.setText(frameGenNow());
            }
            @Override public int paused() { return started ? (paused ? 1 : 0) : -1; }   // the stats page's pause button
            @Override public void paused(boolean p) { if (p) pause(); else unpause(); }
            @Override public String capNote() {
                if (heldForHeat()) return Prefs.HEAT_TEXT;   // the thermal cap holds the rate, whatever was picked
                if (!Prefs.limited(titleId())) return null;
                int v = cap();
                boolean pending = fpsRestartRequired(v) || (v == FrameRateCaps.GAME_OWNED) != gameOwnedAtStart();
                String restart = pending ? "Restart the game to apply " + Prefs.paceLabel(v) + ". " : "";
                // "Above 60 fps is experimental" only where something above 60 is offered; the display's limit when it greys a cap or holds a stored one lower
                String high = FrameRateCaps.above60(Prefs.paceOffered(act, titleId())) ? "Above 60 fps is experimental. " : "";
                String runs = Prefs.screenRunsNote(act, titleId()), why = Prefs.screenNote(act, titleId());
                if (fpsVariantMissing) restart = Prefs.FPS_VARIANT_MISSING + " " + restart;   // the cap's variant is not in the build (Profile.fpsVariant)
                return restart + (runs != null ? runs + " " : why != null ? why + " " : "") + high + "Switching to or from Game owned applies on the next start.";
            }
        };
    }

    /** frame generation's "Now:" line, as SidePanel.refresh writes it */
    private String frameGenNow() {
        String st = Native.frameGenStatus();
        int sp = st.indexOf(' ');
        return dev.peanuts.smooth.DevView.frameGen(this, st, "Now: " + (sp > 0 ? st.substring(sp + 1) : st));
    }

    /**
     * a cap picked while the game runs (the stats page, adb's game do=fps_cap), in the game's log: the pick, whether it applies now or at the next start,
     * and whether the launcher's settings file holds it once written. A 60 picked so on the 0.1.8 release app (Star Ocean The Second Story R, Hogwarts Legacy,
     * 2026-11-24) was not in the next start's settings line, and the run's log had nothing to say whether it had been saved. The file is read off the main thread
     */
    private void noteCapPick(int v) {
        String id = titleId();
        boolean limited = Prefs.limited(id), next = limited && (fpsRestartRequired(v) || (v == FrameRateCaps.GAME_OWNED) != gameOwnedAtStart());
        String what = "frame rate cap: " + (limited ? Prefs.paceLabel(v) : v == 0 ? "Game owned" : v + " fps") + " picked while the game runs, "
                + (next ? "it applies at the next start" : "applied now");
        java.io.File f = new java.io.File(getDataDir(), "shared_prefs/launcher.xml");   // Prefs.of's file
        String key = Prefs.gameKey("fps_cap", id);
        new Thread(() -> {
            String xml;
            try { xml = new String(java.nio.file.Files.readAllBytes(f.toPath()), java.nio.charset.StandardCharsets.UTF_8); } catch (java.io.IOException e) { xml = null; }
            Native.note(what + (FrameRateCaps.savedIn(xml, key, v) ? "; saved for this game" : "; [RED] not in the saved settings (" + f.getName() + ") after the write"));
        }, "cap-pick-note").start();
    }


    private String titleId() { return String.valueOf(getIntent().getStringExtra("title_id")); }

    /**
     * Once per install: how the in-game panel opens, now that it has no visible button (a pill at the right edge for 8 s, touches pass through it). Settings ›
     * Controller: in-game panel says the same
     */
    private void panelHint(FrameLayout root) {
        if (Prefs.panelHinted(this)) return;
        Prefs.panelHinted(this, true);
        int how = Prefs.panelPad(this);
        String pad = how == PadPanel.OPEN_OFF ? "" : how == PadPanel.OPEN_HOME ? "\nController: press Home" : how == PadPanel.OPEN_MINUS_PLUS ? "\nController: hold − and +"
                : "\nController: press Home, or hold − and +";
        TextView h = new TextView(this);
        h.setText("Menu: swipe in from the right edge, or press Back" + pad);
        h.setTextColor(Color.WHITE);
        h.setTextSize(14);
        float dp = getResources().getDisplayMetrics().density;
        int p = Math.round(10 * dp);
        h.setPadding(p, p, p, p);
        android.graphics.drawable.GradientDrawable bg = new android.graphics.drawable.GradientDrawable();
        bg.setColor(0xCC000000);
        bg.setCornerRadius(10 * dp);
        h.setBackground(bg);
        h.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.END | Gravity.CENTER_VERTICAL);
        lp.rightMargin = Math.round(28 * dp);
        root.addView(h, root.indexOfChild(panel), lp);
        h.postDelayed(() -> h.animate().alpha(0).setDuration(600).withEndAction(() -> root.removeView(h)).start(), 8000);
    }

    /**
     * The panel opens over the running game: every pad button the host holds is released and every stick and trigger centred, so the game sees no press stuck
     * while the panel takes the controller (their releases go to the panel)
     */
    private void releaseGameInput() {
        if (controls != null) controls.releaseTimed();
        if (!input) return;
        for (Map.Entry<Integer, HashSet<Integer>> d : gameKeys.entrySet()) for (int k : d.getValue()) Native.key(d.getKey(), k, false);
        gameKeys.clear();
        for (Map.Entry<Integer, int[]> d : deviceAxes.entrySet())
            if (order != null && order.plays(d.getKey()) && d.getValue().length > 0) Native.axes(d.getKey(), d.getValue(), new float[d.getValue().length]);
    }

    /** The in-game panel's Pause */
    void pause() {
        if (!started || paused) return;
        paused = true;
        Native.lifecycle(4);
        Native.motionStop();
        if (padMotion != null) padMotion.pause();
        if (rumble != null) rumble.stopAll();
        pausedView.setVisibility(View.VISIBLE);
    }

    private void unpause() {
        if (!paused) return;
        paused = false;
        pausedView.setVisibility(View.GONE);
        Native.lifecycle(5);
        if (resumedNow) { Native.motionStart(); if (padMotion != null) padMotion.resume(); }
    }

    /**
     * The orientation request, by the display's size (GameOrientation): sensorLandscape from the manifest on a phone (or the one side Screen rotation fixes); none on a large screen (a tablet, a foldable's inner
     * screen), where the system does not turn the display for the request but letterboxes the landscape-locked window inside the portrait-shaped display (the bottom
     * 346 px of a 2172x2352 inner screen showed the wallpaper). Without a request the window is the whole display and the present fits the 16:9 picture into it, so a
     * resize (the window's size changes, surfaceChanged) stands in for the rotation. Not resizeableActivity, minAspectRatio or the compat-override properties: the window
     * is already resizable (targetSdk 35), and these only change which part of the display the system gives a window that asks for an orientation, not the request
     */
    private void fitOrientation() {
        int side = Prefs.rotation(this);
        int want = !orientationFixed() ? android.content.pm.ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED
                : side == Prefs.ROTATION_FIXED ? android.content.pm.ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE   // #899: one side, the sensor never flips it
                : side == Prefs.ROTATION_REVERSE ? android.content.pm.ActivityInfo.SCREEN_ORIENTATION_REVERSE_LANDSCAPE
                : android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE;
        if (getRequestedOrientation() != want) setRequestedOrientation(want);
    }
    /** Whether the window asks for landscape (GameOrientation): Settings › Screen rotation Landscape or a fixed side, on a phone; Automatic asks for nothing */
    private boolean orientationFixed() {
        // DeX or another external display (PR #73): the activity's own display is not the default one, so the desktop sizes the window and the monitor's orientation decides.
        // The activity's display is what counts: screen recording, casting and virtual displays appear in DisplayManager.getDisplays() and must not unlock the phone.
        android.view.Display d = getDisplay();
        if (d != null && d.getDisplayId() != android.view.Display.DEFAULT_DISPLAY) return false;
        android.graphics.Rect b = getWindowManager().getMaximumWindowMetrics().getBounds();
        return GameOrientation.fixedLandscape(b.width(), b.height(), getResources().getDisplayMetrics().density, Prefs.rotationAuto(this));
    }

    /** Full screen: the status and navigation bars (and the swipe handle) are hidden, a swipe from the edge shows them for a moment; the picture also runs under a display cutout */
    private void immersive() {
        getWindow().getAttributes().layoutInDisplayCutoutMode = android.view.WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
        getWindow().setDecorFitsSystemWindows(false);
        android.view.WindowInsetsController c = getWindow().getInsetsController();
        if (c == null) return;
        c.setSystemBarsBehavior(android.view.WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        c.hide(android.view.WindowInsets.Type.systemBars());
    }

    @Override public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (usbPads != null) usbPads.focus(resumedNow && (hasFocus || dev.peanuts.ingame.Pop.showing()));   // the menu's own dialogs take its buttons too (Pop.feed)
        if (hasFocus && controls != null) controls.refreshPrefs();   // back from Settings (on-screen controller page): its changes
        if (hasFocus) immersive();   // the bars come back after a dialog, the keyboard or the notification shade
        else { combo.reset(); if (controls != null) controls.releaseTimed(); }   // a dialog or the background: the combination's keys may come up elsewhere
        // Gamepad sticks, triggers and a DualShock's d-pad (hat axes) come as joystick motion events, which Android batches by default and hands over at the window's next
        // frame (Choreographer): up to one display refresh late (16.7 ms at 60 Hz), later when the main thread is busy then. Unbuffered, each reaches onGenericMotionEvent
        // and the host (Native.axes) as it arrives; the game reads it at its next input read. Button presses (key events) were never batched. Asked of the window's root
        // once it is attached (focus), so its ViewRootImpl takes it (View.requestUnbufferedDispatch(int), API 30)
        if (hasFocus) getWindow().getDecorView().requestUnbufferedDispatch(InputDevice.SOURCE_CLASS_JOYSTICK);
    }

    @Override public void onTopResumedActivityChanged(boolean top) { super.onTopResumedActivityChanged(top); topResumed = top; if (top) dev.peanuts.companion.Companion.gameOnTop(this); else if (started) pinStart(); }   // back in front (Recents may have moved it to another display): the game goes back to its display, the companion where it belongs (#183)
    @Override protected void onStart() {
        super.onStart();
        if (!started) return;
        // back from the background: stays suspended (4 before 2, so the host never lets it run in between) until the tap
        long ctlAt = controllersOpenAt; controllersOpenAt = 0;   // back from the Controllers page the game menu opened: no pause, unless the page went to the background or it is long ago
        boolean fromControllers = ctlAt > 0 && android.os.SystemClock.elapsedRealtime() - ctlAt < CONTROLLERS_NO_PAUSE_MS && dev.peanuts.controllers.PadPrefs.pageLeftAt(this) < ctlAt;
        if (stopped && !paused && !fromControllers && Prefs.pauseOnReturn(this, titleId()) && !getIntent().getBooleanExtra("no_pause", false) && !dev.peanuts.local.LocalStart.active()) {   // not in a local room (LocalStart)
            paused = true; Native.lifecycle(4);
            if (!controls.editing()) pausedView.setVisibility(View.VISIBLE);   // the layout editor stays usable; its Done shows Paused (onEditEnd)
        }
        stopped = false;
        hostInBackground = false;
        pinStart();   // the thread placement loop ended at the stop (pinTick)
        dev.peanuts.companion.Companion.back(this);   // the companion returns to the second display with the game (it left at onStop)
        // Another app took the audio focus for good while the game was away (AudioFocus): no gain would come, and the game stayed silent. Asked for again here
        if (audio != null && focus != null && focusState.askAgain()) {
            if (requestFocus()) { Native.note("audio focus asked for again on the return: granted"); Native.audioInterrupt(false); }
            else Native.note("audio focus asked for again on the return: refused");
        }
        // Play with other apps' sound (no focus): the sound on the return follows the audio mode as it is now, only a call still going on keeps it interrupted
        if (audio != null && audioMode != null) Native.audioInterrupt(AudioFocus.interrupts(audio.getMode()));
        Native.lifecycle(2);
    }
    @Override protected void onResume() {
        super.onResume();
        resumedNow = true;   // also before the start: start() can come after the first onResume (the readiness check), and hostSetup() then starts the sensors
        if (!started) return;
        if (usbPads != null) usbPads.focus(hasWindowFocus() || dev.peanuts.ingame.Pop.showing());
        Native.lifecycle(3);
        rotationWatch.resume();   // told again, then every turn while resumed (#811: a half turn between the landscape sides changes no configuration)
        for (int id : pads) padSetup(id);   // the Controllers page may have changed a controller's setup while this screen was away
        if (rumble != null) rumble.reroute(pads);
        if (!paused) { Native.motionStart(); if (padMotion != null) padMotion.resume(); }   // paused: the sensors stay off (they would wake the host at their rate for a frozen game); unpause starts them
    }
    private boolean resumedNow;
    /** The game menu opened the Controllers page (InGamePanel): the return from it is no trip to the background that pause-on-return is for, once */
    private long controllersOpenAt;   // SystemClock.elapsedRealtime, 0 for none
    private static final long CONTROLLERS_NO_PAUSE_MS = 10 * 60 * 1000L;
    void controllersOpened() { controllersOpenAt = android.os.SystemClock.elapsedRealtime(); }
    /** Each player's controller (device id, -1 for none or the on-screen controls), for the Controllers page opened over the game */
    int[] playerDevices() {
        int[] by = new int[8];
        java.util.Arrays.fill(by, -1);
        for (int id : pads) { int p = Native.devicePlayer(id); if (p >= 0 && p < by.length) by[p] = id; }
        return by;
    }
    /** A controller's own setup (the Controllers page, per model) to the host: its button map and sticks, at once on its player */
    private void padSetup(int id) {
        InputDevice d = InputDevice.getDevice(id);
        if (d == null) return;
        dev.peanuts.controllers.PadSetup s = dev.peanuts.controllers.PadPrefs.get(this, d);
        Native.deviceSetup(id, s.map, s.dzLeft, s.dzRight, s.rangeLeft, s.rangeRight, s.invert());
    }
    @Override protected void onPause() {
        runningDisplayMode.clear(this);   // a background activity keeps no display request
        resumedNow = false;
        if (usbPads != null) usbPads.focus(false);   // another app is in front, also when a dialog had the focus
        rotationWatch.pause();   // #811
        if (controls != null) controls.releaseTimed();
        if (started) { Native.motionStop(); if (padMotion != null) padMotion.pause(); Native.lifecycle(0); }
        if (started && !isChangingConfigurations() && controls != null) GameCapture.keepFrame(this, gameSurface, controls.pictureRect(), titleId());   // the layout editor's background
        super.onPause();
    }
    @Override protected void onStop() {
        if (started) { stopped = true; if (!isChangingConfigurations()) hostInBackground = true; Native.lifecycle(1); }
        if (!isChangingConfigurations()) dev.peanuts.companion.Companion.away();   // Home or another app is in front: the companion's window leaves the second display (a Presentation outlives its activity's stop)
        super.onStop();
    }
    @Override public void onConfigurationChanged(Configuration c) {
        super.onConfigurationChanged(c);
        fitOrientation();   // a fold or an unfold changes the display: the other screen may want the other answer
        dev.peanuts.screens.TvPicture.fit(this);   // the game moved to a TV or back to the device's screen (#358)
        if (started) rotationWatch.now();   // through RotationWatch, which tells the host only a change (#811)
    }

    @Override public void surfaceCreated(SurfaceHolder h) { Native.setSurface(h.getSurface()); }
    // The replay letterboxes the game's 16:9 picture into the window (vka_present.c); TouchControls gives the host that rectangle (nxhost_touch_layout) with its own size
    @Override public void surfaceChanged(SurfaceHolder h, int format, int w, int ht) { Native.setSurface(h.getSurface()); }
    @Override public void surfaceDestroyed(SurfaceHolder h) { Native.setSurface(null); }

    private static boolean gamepad(int source) {
        return (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD || (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
                || (source & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD;
    }

    /** Gamepads and joysticks only: a keyboard with arrow keys (SOURCE_DPAD) gets a player from its first pad key, if it ever sends one (PadOrder.active) */
    private static boolean gamepadLike(InputDevice d) {
        return d != null && !d.isVirtual() && (d.supportsSource(InputDevice.SOURCE_GAMEPAD) || d.supportsSource(InputDevice.SOURCE_JOYSTICK));
    }
    /** What PadOrder ranks a device by: external, gamepad buttons with a stick, a vendor ID; never its name */
    private static PadOrder.Pad pad(InputDevice d) {
        boolean[] keys = d.hasKeys(KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B);
        boolean full = keys[0] && keys[1] && d.getMotionRange(MotionEvent.AXIS_X, InputDevice.SOURCE_JOYSTICK) != null
                && d.getMotionRange(MotionEvent.AXIS_Y, InputDevice.SOURCE_JOYSTICK) != null;
        return new PadOrder.Pad(d.getId(), d.getDescriptor(), d.getName(), d.isExternal(), full, d.getVendorId());
    }
    /** A pad key that gives a device without a player one (the keys the host takes: gamepad buttons and the D-pad) */
    private static boolean padKey(int code) {
        return KeyEvent.isGamepadButton(code) || code == KeyEvent.KEYCODE_DPAD_UP || code == KeyEvent.KEYCODE_DPAD_DOWN || code == KeyEvent.KEYCODE_DPAD_LEFT
                || code == KeyEvent.KEYCODE_DPAD_RIGHT || code == KeyEvent.KEYCODE_DPAD_CENTER;
    }

    /**
     * The host moves a controller to another player when the game does not read its own (input_android.c fill: after a connect or a disconnect, when the game's supported
     * npads change, when its controller applet opens), so the players are looked at once a second and the rumble follows them
     */
    private final java.util.HashMap<Integer, Integer> padPlayer = new java.util.HashMap<>();
    private final Runnable padPlayers = new Runnable() {
        @Override public void run() {
            boolean moved = false;
            for (int id : pads) { int p = Native.devicePlayer(id); Integer was = padPlayer.put(id, p); if (was != null && was != p) moved = true; }
            padPlayer.keySet().retainAll(pads);
            if (moved && rumble != null) rumble.reroute(pads);
            if (usbPads != null) usbPads.lights();
            ui.postDelayed(this, 1000);
        }
    };

    @Override public void onInputDeviceAdded(int id) {
        InputDevice d = InputDevice.getDevice(id);
        if (order != null && gamepadLike(d)) order.connected(pad(d));
        deviceAxes.remove(id);
    }
    @Override public void onInputDeviceRemoved(int id) {
        Native.deviceRemoved(id); deviceAxes.remove(id);
        if (padMotion != null) padMotion.detach(id);
        if (order != null) order.removed(id);
        if (pads.remove(id)) {   // reroute rumble when a gamepad disconnects
            if (pads.isEmpty()) controls.setGamepad(false);   // the last one gone: Auto shows the on-screen controls again
            if (rumble != null) rumble.reroute(pads);
        }
        if (pads.isEmpty()) dev.peanuts.companion.CompanionBeside.gamepad(this, false);   // the last controller gone: the game full screen for the touch controls
    }
    private void padConnected(int id) {
        if (!pads.add(id)) return;   // the on-screen controls hide at its first input (Auto), not here
        dev.peanuts.companion.CompanionBeside.gamepad(this, true);   // a controller: the companion may share the screen
        if (rumble != null) rumble.route(id);
        if (padMotion != null) padMotion.attach(id);
    }
    @Override public void onInputDeviceChanged(int id) { deviceAxes.remove(id); }

    @Override public boolean dispatchKeyEvent(KeyEvent e) {
        if (dev.peanuts.build.ShaderCapture.active(this) && gamepad(e.getSource())) return true;   // no gameplay input during preparation
        if (prewarmCover != null && gamepad(e.getSource())) return super.dispatchKeyEvent(e);   // Preparing shaders: the pad moves over its buttons; nothing goes to the game or the panel under it
        if (dev.peanuts.ui.StartCover.takesPad() && gamepad(e.getSource())) return super.dispatchKeyEvent(e);   // the start screen's failure card: the pad moves over Share log and Close
        if (panel == null) return super.dispatchKeyEvent(e);   // no host for this game (onCreate): only the message is shown
        e = InGamePanel.minusKey(this, e, prewarmCover != null || paused || !input || dev.peanuts.ui.StartCover.takesPad());   // a controller without a Select button has its − on Back (#2983)
        // A controller opens and closes the in-game panel (PadPanel.Combo: Home, or − and + held; Settings › Controller: in-game panel); while it is open the pad moves
        // through it and the game gets no pad keys. A key the panel took a press of stays the panel's until it comes up
        int k = e.getKeyCode();
        boolean down = e.getAction() == KeyEvent.ACTION_DOWN, up = e.getAction() == KeyEvent.ACTION_UP;
        if (InGamePanel.backKey(this, e, prewarmCover != null)) return true;   // the controller's Back pressed opens the game menu, held the quick menu (not under the cover, in preparation, in the controller applet)
        if (InGamePanel.quickKey(this, e)) return true;   // the player's own button for the quick menu (dev.peanuts.ui.QuickButton)
        if (gamepad(e.getSource()) || k == KeyEvent.KEYCODE_BUTTON_MODE) {
            int c = InGamePanel.key(this, combo, k, down, e.getRepeatCount(), e.getEventTime());   // Home held opens the quick menu
            if (c == PadPanel.TOGGLE) { InGamePanel.toggle(this, true); return true; }   // Home pressed opens the game menu, or closes either menu
            if (c == PadPanel.EAT) { if (up) panelKeys.remove(k); return true; }   // the pair's release after it fired (the panel may have taken its press)
            long due = combo.due();
            ui.removeCallbacks(comboHeld);
            if (due >= 0) ui.postAtTime(comboHeld, due);   // the event's time is uptimeMillis
        }
        if (InGamePanel.menuKey(this, e, gamepad(e.getSource()))) return true;   // the game menu has the controller while it is open
        if (panel.isOpen() && gamepad(e.getSource())) {
            boolean took = panel.padKey(e);
            if (took && down) panelKeys.add(k);
            if (up) panelKeys.remove(k);
            return took || super.dispatchKeyEvent(e);
        }
        if (gamepad(e.getSource()) && panelKeys.contains(k)) { if (up) panelKeys.remove(k); return true; }
        if (paused && gamepad(e.getSource())) {   // paused: A or Start continues; no pad key reaches the game
            if (e.getAction() == KeyEvent.ACTION_UP && (e.getKeyCode() == KeyEvent.KEYCODE_BUTTON_A || e.getKeyCode() == KeyEvent.KEYCODE_BUTTON_START)) unpause();
            return true;
        }
        // Back from the phone and keyboard keys stay with the launcher: the host takes only pad buttons
        // A device without a player gets one from its first pad key (PadOrder.active: a phone's own gamepad-like device that never sends one takes none)
        PadOrder.Pad usb = usbPads == null ? null : usbPads.pad(e.getDeviceId());   // a controller Peanuts reads over USB (UsbPad): no Android device
        if (input && gamepad(e.getSource()) && (usb != null || e.getDevice() != null && !e.getDevice().isVirtual())
                && (e.getAction() == KeyEvent.ACTION_DOWN || e.getAction() == KeyEvent.ACTION_UP)
                && (order.plays(e.getDeviceId()) || e.getAction() == KeyEvent.ACTION_DOWN && padKey(e.getKeyCode()) && order.active(usb != null ? usb : pad(e.getDevice())))
                && (CtrlScreen.key(e) || Native.key(e.getDeviceId(), e.getKeyCode(), e.getAction() == KeyEvent.ACTION_DOWN))) {   // CtrlScreen: the Players window's own handling
            HashSet<Integer> held = gameKeys.computeIfAbsent(e.getDeviceId(), x -> new HashSet<>());
            if (down) { held.add(k); order.used(e.getDeviceId()); } else held.remove(k);   // used: at a TV the handheld's own controls just pressed keep their player
            padConnected(e.getDeviceId());
            if (down) controls.setGamepad(true);   // Auto: a controller used hides the on-screen controls
            return true;
        }
        return super.dispatchKeyEvent(e);
    }

    // The axes the host reads (input_map.h), and per device the ones it has (InputDevice.getMotionRange): absent axes would read 0 and pull a stick or trigger back
    private static final int[] AXES = {MotionEvent.AXIS_X, MotionEvent.AXIS_Y, MotionEvent.AXIS_Z, MotionEvent.AXIS_RZ, MotionEvent.AXIS_RX, MotionEvent.AXIS_RY,
            MotionEvent.AXIS_HAT_X, MotionEvent.AXIS_HAT_Y, MotionEvent.AXIS_LTRIGGER, MotionEvent.AXIS_RTRIGGER, MotionEvent.AXIS_GAS, MotionEvent.AXIS_BRAKE};
    private final HashMap<Integer, int[]> deviceAxes = new HashMap<>();
    private final float[] axisValues = new float[AXES.length];

    private int[] axesOf(InputDevice d, int source) {
        int[] have = deviceAxes.get(d.getId());
        if (have != null) return have;
        int n = 0;
        int[] tmp = new int[AXES.length];
        for (int a : AXES) if (d.getMotionRange(a, source) != null) tmp[n++] = a;
        have = Arrays.copyOf(tmp, n);
        deviceAxes.put(d.getId(), have);
        return have;
    }

    @Override public boolean onGenericMotionEvent(MotionEvent e) {
        if (dev.peanuts.build.ShaderCapture.active(this)) return true;   // no gameplay input during preparation
        if (InGamePanel.menuMotion(this, e)) return true;   // the stick moves the game menu's selection
        if (panel != null && panel.isOpen() && (e.getSource() & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK) return panel.padMotion(e);   // the panel's, never the game's
        PadOrder.Pad usb = usbPads == null ? null : usbPads.pad(e.getDeviceId());   // a controller Peanuts reads over USB (UsbPad): no Android device, its axes are its reports'
        if (!input || panel.isOpen() || paused || (e.getSource() & InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK || e.getAction() != MotionEvent.ACTION_MOVE || e.getDevice() == null && usb == null)
            return super.onGenericMotionEvent(e);
        int[] have = usb != null ? Xbox360Report.AXES : axesOf(e.getDevice(), e.getSource());
        for (int i = 0; i < have.length; i++) axisValues[i] = e.getAxisValue(have[i]);
        // A device without a player gets one when a stick or trigger is pushed past half (PadOrder.wakes), not from a resting stick's noise
        if (!order.plays(e.getDeviceId()) && !((usb != null || gamepadLike(e.getDevice())) && PadOrder.wakes(axisValues, have.length) && order.active(usb != null ? usb : pad(e.getDevice()))))
            return super.onGenericMotionEvent(e);
        if (PadOrder.wakes(axisValues, have.length)) controls.setGamepad(true);   // Auto: a stick or trigger pushed past half hides the on-screen controls
        return Native.axes(e.getDeviceId(), have, axisValues) || super.onGenericMotionEvent(e);   // the host reads have.length values
    }


    /** Back (the phone's button or its edge swipe) opens and closes the in-game panel, which has Stop; while the controller applet's join screen shows, it cancels that */
    @SuppressWarnings("deprecation")
    @Override public void onBackPressed() { if (prewarmCover != null) return; /* Preparing shaders has its own Close; the panel is under it */ if (dev.peanuts.build.ShaderCapture.active(this)) { dev.peanuts.build.ShaderCapture.cancel(this); return; } /* Back cancels preparation */ if (panel != null && !panel.isOpen() && CtrlScreen.back()) return; if (panel != null) InGamePanel.back(this); /* the game menu, or one step back in the quick menu (InGamePanel) */ else end(); }

    // For CtrlScreen: the view tree it goes into (under the in-game panel); whether the on-screen controls may take player 1 (they are not Off, and the device has
    // no controls of its own, as a phone); the on-screen controls kept shown beside controllers while they are player 1
    FrameLayout rootView() { return rootView; }
    View panelView() { return panel; }
    boolean touchOffered() {
        if (TouchControls.mode(this, titleId()) == TouchControls.MODE_OFF || !controls.available()) return false;   // the game's own Show when it has one
        for (PadOrder.Pad p : gamepads()) if (PadOrder.own(p)) return false;
        return true;
    }
    void touchPlays(boolean on) { controls.setTouchPlays(on); }
    /** A TV or monitor: the game is on one, or one is connected (the controllers are the players there, PadOrder.tv) */
    private boolean onTv() { return dev.peanuts.screens.Screens.onTv(this) || dev.peanuts.screens.Screens.tvConnected(this); }
}
