// The launcher's JNI shim (dev.nxnative.android.Native): starts the host's nxhost_main on a thread of its own and carries the host's output to a log file and to logcat.
// It also hands the game screen's Surface, the input events and the Activity lifecycle on to the host, and runs the Vulkan selftest, through the C entry points libnxhost.so
// exports (dm/host/android/input_android.h, dm/gfx/vk_android/vk_android.h). They are weak, so a host without one still loads, and the call does nothing (android/README.md).
#define _GNU_SOURCE   // cpu_set_t and sched_setaffinity (thread placement)
#include <android/log.h>
#include <dirent.h>
#include <sched.h>
#include <android/native_window_jni.h>
#include <errno.h>
#include <fcntl.h>
#include <jni.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/prctl.h>
#include <ucontext.h>
#include <time.h>
#include <unistd.h>

#define TAG "nxnative"
#define HOST_STACK (8u << 20)   // guest code runs on this thread (main.c guest_main): a deep stack, as the Mac's main thread has

int nxhost_main(int argc, char **argv);

// ---- The host's launcher interface: the headers are the host's own, so a signature change there fails here at compile time; every entry point is weak ----
#include "input_android.h"
#include "jni_strs.h"
#include "launch_log.h"
#include "vk_android.h"
#pragma weak nxhost_env_changed
void nxhost_env_changed(void);
#pragma weak nxhost_set_window
#pragma weak nxhost_vk_selftest
#pragma weak nxhost_input_device_added
#pragma weak nxhost_input_device_removed
#pragma weak nxhost_input_key
#pragma weak nxhost_input_axes
#pragma weak nxhost_input_motion
#pragma weak nxhost_input_touch
#pragma weak nxhost_touch_layout
#pragma weak nxhost_touch_controls_enable
#pragma weak nxhost_touch_controls_set
#pragma weak nxhost_touch_controls_state
#pragma weak nxhost_motion_start
#pragma weak nxhost_motion_stop
#pragma weak nxhost_motion_rotation
#pragma weak nxhost_motion_sens
void nxhost_motion_sens(float factor);
#pragma weak nxhost_lifecycle
#pragma weak nxhost_paused
#pragma weak nxhost_audio_interrupt
#pragma weak nxhost_audio_route_changed
#pragma weak nxhost_amiibo_state
#pragma weak nxhost_amiibo_scan
#pragma weak nxhost_amiibo_remove
#pragma weak nxhost_audio_volume
void nxhost_audio_volume(float gain);
#pragma weak nxhost_fps
#pragma weak nxhost_display_rate
#pragma weak nxhost_display_revote
#pragma weak nxhost_overlay_set
#pragma weak nxhost_overlay_state
#pragma weak nxhost_framegen_set
#pragma weak nxhost_framegen_quality
#pragma weak nxhost_framegen_status
#pragma weak nxhost_framegen_engine
#pragma weak nxhost_picture_place
#pragma weak nxhost_fps_cap_set
#pragma weak nxhost_fps_cap_status
#pragma weak nxhost_input_device_player
#pragma weak nxhost_input_device_first
#pragma weak nxhost_rumble_callback
#pragma weak nxhost_rumble_route
#pragma weak nxhost_fps_limit_set
void nxhost_fps_limit_set(int fps);   // hle_fpslock.c: the frame limiter, live from the in-game panel
#pragma weak nxhost_fps_decouple_set
void nxhost_fps_decouple_set(int on);
#pragma weak nxhost_fps_hold60_set
void nxhost_fps_hold60_set(int on);   // hle_fpslock.c: a steps framework held at one step a frame at the cap of 60, live from the in-game panel   // hle_fpslock.c: sead's controller at the measured rate, live from the in-game panel
#pragma weak nxhost_text_input_callback
#pragma weak nxhost_user_select_callback
#pragma weak nxhost_ctrl_callback
#pragma weak nxhost_ctrl_state
#pragma weak nxhost_ctrl_button
#pragma weak nxhost_program_callback
#pragma weak nxhost_program_open_users

// ---- Log: the host's stdout and stderr go straight into the log file (nothing is lost when the process dies), and a thread copies new lines to logcat ----
// At the end of the file the thread sleeps until the file is written (inotify IN_MODIFY), not on a 20 ms timer: the timer woke it 50 times a second for the whole game,
// though the host writes a few lines a second once a level runs (power: every wakeup of an idle core costs). Without inotify it falls back to the timer
static int g_log_fd = -1;
static char g_log_path[1024];
static void log_wait(int in) {
    if (in >= 0) { char ev[512]; if (read(in, ev, sizeof ev) > 0 || errno == EINTR) return; }   // blocks until a write (several events in one read)
    struct timespec ts = {0, 20000000}; nanosleep(&ts, NULL);
}
static void *logcat_tail(void *p) {
    (void)p; prctl(PR_SET_NAME, "nxlog");
    int fd = open(g_log_path, O_RDONLY | O_CLOEXEC); if (fd < 0) return NULL;
    int in = inotify_init1(IN_CLOEXEC);   // (blocking reads)
    if (in >= 0 && inotify_add_watch(in, g_log_path, IN_MODIFY) < 0) { close(in); in = -1; }
    char buf[8192]; size_t have = 0;
    for (;;) {
        ssize_t n = read(fd, buf + have, sizeof buf - 1 - have);
        if (n <= 0) { log_wait(in); continue; }   // (a write between the read and the wait leaves an event: the wait returns at once)
        have += (size_t)n; buf[have] = 0;
        char *s = buf, *e;
        while ((e = memchr(s, '\n', have - (size_t)(s - buf)))) {
            *e = 0;
            int prio = strstr(s, "FATAL") || strstr(s, "CRASH") ? ANDROID_LOG_ERROR : strstr(s, "[RED]") ? ANDROID_LOG_WARN : ANDROID_LOG_INFO;
            __android_log_write(prio, TAG, s);
            s = e + 1;
        }
        have -= (size_t)(s - buf);
        if (have == sizeof buf - 1) { __android_log_write(ANDROID_LOG_INFO, TAG, buf); have = 0; }   // a line longer than the buffer goes out in pieces
        else memmove(buf, s, have);
    }
    return NULL;
}
static int log_open(const char *path) {
    if (g_log_fd >= 0) return 0;   // one log per process
    snprintf(g_log_path, sizeof g_log_path, "%s", path);
    g_log_fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND | O_CLOEXEC, 0644);
    if (g_log_fd < 0) { __android_log_print(ANDROID_LOG_ERROR, TAG, "cannot open the log %s: %s", path, strerror(errno)); return -1; }
    fflush(stdout); fflush(stderr);
    dup2(g_log_fd, 1); dup2(g_log_fd, 2);
    setvbuf(stdout, NULL, _IOLBF, 0); setvbuf(stderr, NULL, _IONBF, 0);
    pthread_t t; if (!pthread_create(&t, NULL, logcat_tail, NULL)) pthread_detach(t);
    return 0;
}

// ---- The run's exit record (ExitWatch.java): the launcher wrote "state=running" before the start; how the process ends is appended here, so the launcher can tell
// the player what happened. A native crash or an abort appends "state=native" from a signal handler installed before the host's own (crash.c on_crash prints the
// whole crash into the log and then hands the signal on to the handler that was there before: this one, which hands it on to debuggerd for the tombstone). Only
// async-signal-safe calls in the handler: open, write, close, sigaction, raise; the numbers are formatted by hand ----
static char g_exit_path[1024];
static _Atomic int g_exit_written;
static struct sigaction g_exit_prev[NSIG];
static const int g_exit_sigs[] = {SIGSEGV, SIGBUS, SIGILL, SIGTRAP, SIGABRT, SIGFPE};
static size_t rec_str(char *b, size_t n, const char *s) { while (*s) b[n++] = *s++; return n; }
static size_t rec_num(char *b, size_t n, unsigned long long v, int hex) {
    char t[24]; int k = 0;
    if (hex) { n = rec_str(b, n, "0x"); do { t[k++] = "0123456789abcdef"[v & 15]; v >>= 4; } while (v); }
    else do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (k) b[n++] = t[--k];
    return n;
}
static void exit_append(const char *text, size_t len) {
    if (!g_exit_path[0]) return;
    int fd = open(g_exit_path, O_WRONLY | O_APPEND | O_CLOEXEC);
    if (fd < 0) return;
    if (write(fd, text, len) < 0) {}
    close(fd);
}
static void on_exit_signal(int sig, siginfo_t *si, void *uc_) {
    if (!atomic_exchange(&g_exit_written, 1)) {   // the first crashing thread only
        char b[160]; size_t n = 0;
        n = rec_str(b, n, "state=native\nsig="); n = rec_num(b, n, (unsigned)sig, 0);
        n = rec_str(b, n, "\naddr="); n = rec_num(b, n, (unsigned long long)(uintptr_t)si->si_addr, 1);
#if defined(__aarch64__)
        n = rec_str(b, n, "\npc="); n = rec_num(b, n, (unsigned long long)((ucontext_t *)uc_)->uc_mcontext.pc, 1);
#endif
        n = rec_str(b, n, "\n");
        exit_append(b, n);
    }
    // On to the handler before this one (debuggerd's): a fault returns and runs the instruction again into it, the others are raised again (as crash.c does)
    sigaction(sig, &g_exit_prev[sig], NULL);
    if (sig == SIGSEGV || sig == SIGBUS || sig == SIGILL || sig == SIGTRAP || sig == SIGFPE) return;
    sigset_t un; sigemptyset(&un); sigaddset(&un, sig); pthread_sigmask(SIG_UNBLOCK, &un, NULL);
    raise(sig);
}
static void exit_record_install(const char *path) {
    if (!path || !*path || g_exit_path[0]) return;
    snprintf(g_exit_path, sizeof g_exit_path, "%s", path);
    struct sigaction sa = {.sa_sigaction = on_exit_signal, .sa_flags = SA_SIGINFO | SA_ONSTACK};
    sigemptyset(&sa.sa_mask);
    for (size_t i = 0; i < sizeof g_exit_sigs / sizeof *g_exit_sigs; i++) sigaction(g_exit_sigs[i], &sa, &g_exit_prev[g_exit_sigs[i]]);
    fprintf(stderr, "[nxlaunch] exit record: %s\n", path);
}
// DM_TEST_CRASH=native (the test app only: the launcher drops the line in the play app and the release): a fault on a thread of its own 10 s after the start, to try the
// crash path and the launcher's notice
static void *test_crash_thread(void *p) {
    (void)p; prctl(PR_SET_NAME, "nxtestcrash");
    struct timespec ts = {10, 0}; nanosleep(&ts, NULL);
    fprintf(stderr, "[RED] [nxlaunch] DM_TEST_CRASH=native: faulting on purpose\n");
    *(volatile int *)(uintptr_t)8 = 1;
    return NULL;
}

// ---- The host thread ----
static struct { int argc; char **argv; } g_run;
static _Atomic int g_started;
static void *host_thread(void *p) {
    (void)p; prctl(PR_SET_NAME, "nxhost");
    fprintf(stderr, "[nxlaunch] nxhost_main starts on its own thread (%u MiB stack)\n", HOST_STACK >> 20);
    int rc = nxhost_main(g_run.argc, g_run.argv);
    fprintf(stderr, "[nxlaunch] nxhost_main returned %d: the game ended\n", rc);
    { char b[48]; size_t n = rec_str(b, 0, "state=host_exit\nrc="); if (rc < 0) { b[n++] = '-'; n = rec_num(b, n, (unsigned long long)-(long long)rc, 0); } else n = rec_num(b, n, (unsigned)rc, 0); b[n++] = '\n'; exit_append(b, n); }
    struct timespec ts = {0, 300000000}; nanosleep(&ts, NULL);   // logcat_tail's last lines
    _exit(rc);   // the host cannot be started twice in one process: the game process ends with it
}
static char *jstr(JNIEnv *env, jstring s) { const char *c = (*env)->GetStringUTFChars(env, s, NULL); char *r = strdup(c ? c : ""); if (c) (*env)->ReleaseStringUTFChars(env, s, c); return r; }

// ---- The keyboard applet's input box (nxhost_text_input_callback): TextInput.ask shows the dialog on the UI thread and blocks until it is confirmed. The guest thread that
// opened the keyboard does not enter the VM itself: a thread of this shim, attached for the call, makes it while the guest thread waits in pthread_join (guest threads
// carry the guest's state in their registers and slots, and one that ended while attached would abort the process). Strings cross as UTF-8 byte arrays: NewStringUTF
// takes modified UTF-8, which a character outside the BMP in the game's text would break ----
static JavaVM *g_vm;
static jclass g_ti_class; static jmethodID g_ti_ask;
typedef struct { const char *title, *sub, *guide, *initial; int max_chars, min_chars; char *out; int out_cap, ok; } text_req;
static jbyteArray jbytes(JNIEnv *env, const char *s) {
    jsize n = (jsize)strlen(s); jbyteArray a = (*env)->NewByteArray(env, n);
    if (a && n) (*env)->SetByteArrayRegion(env, a, 0, n, (const jbyte *)s);
    return a;
}
static void *text_input_thread(void *p) {
    text_req *q = p; JNIEnv *env = NULL;
    JavaVMAttachArgs a = {JNI_VERSION_1_6, "nxkeyboard", NULL};
    if ((*g_vm)->AttachCurrentThread(g_vm, &env, &a) != JNI_OK) { fprintf(stderr, "[RED] [nxlaunch] keyboard: cannot attach to the VM: cancel\n"); return NULL; }
    jbyteArray t = jbytes(env, q->title), s = jbytes(env, q->sub), g = jbytes(env, q->guide), i = jbytes(env, q->initial);
    jbyteArray r = (*env)->CallStaticObjectMethod(env, g_ti_class, g_ti_ask, t, s, g, i, (jint)q->max_chars, (jint)q->min_chars);
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionDescribe(env); (*env)->ExceptionClear(env); fprintf(stderr, "[RED] [nxlaunch] keyboard: TextInput.ask threw: cancel\n"); r = NULL; }
    if (r && q->out_cap > 0) {
        jsize n = (*env)->GetArrayLength(env, r); if (n > q->out_cap - 1) n = q->out_cap - 1;
        (*env)->GetByteArrayRegion(env, r, 0, n, (jbyte *)q->out); q->out[n] = 0; q->ok = 1;
    }
    (*g_vm)->DetachCurrentThread(g_vm);   // (frees the local references)
    return NULL;
}
static int text_input(void *ctx, const char *title, const char *sub, const char *guide, const char *initial, int max_chars, int min_chars, char *out, int out_cap) {
    (void)ctx; text_req q = {title, sub, guide, initial, max_chars, min_chars, out, out_cap, 0};
    pthread_t t; int e = pthread_create(&t, NULL, text_input_thread, &q);
    if (e) { fprintf(stderr, "[RED] [nxlaunch] keyboard: cannot start its thread: %s: cancel\n", strerror(e)); return 0; }
    pthread_join(t, NULL);
    return q.ok;
}
static void text_input_setup(JNIEnv *env) {
    if (!nxhost_text_input_callback) { fprintf(stderr, "[nxlaunch] keyboard: not in this host (the applet cancels)\n"); return; }
    jclass k = (*env)->FindClass(env, "dev/nxnative/android/TextInput");
    jmethodID m = k ? (*env)->GetStaticMethodID(env, k, "ask", "([B[B[B[BII)[B") : NULL;
    if (!m || (*env)->GetJavaVM(env, &g_vm) != JNI_OK) { (*env)->ExceptionClear(env); fprintf(stderr, "[RED] [nxlaunch] keyboard: no TextInput.ask: the applet cancels\n"); return; }
    g_ti_class = (*env)->NewGlobalRef(env, k); g_ti_ask = m;
    nxhost_text_input_callback(text_input, NULL);
}

// ---- The user selector (nxhost_user_select_callback): UserPicker.ask shows the picker on the UI thread and blocks until a user is picked or it is cancelled; called the
// way the input box is (a thread of this shim attached for the call while the guest thread waits). The names cross as one UTF-8 byte array, one name a line ----
static jclass g_up_class; static jmethodID g_up_ask;
typedef struct { const char *const *names; const int *offered; int n, def, pick; } user_req;
static void *user_select_thread(void *p) {
    user_req *q = p; JNIEnv *env = NULL; q->pick = -1;
    JavaVMAttachArgs a = {JNI_VERSION_1_6, "nxusers", NULL};
    if ((*g_vm)->AttachCurrentThread(g_vm, &env, &a) != JNI_OK) { fprintf(stderr, "[RED] [nxlaunch] user selector: cannot attach to the VM: cancel\n"); return NULL; }
    size_t len = 0;
    int ok_len = 1;
    for (int i = 0; i < q->n; i++) {
        size_t sl = strlen(q->names[i]);
        if (sl >= SIZE_MAX - len - 1) { ok_len = 0; break; }
        len += sl + 1;
    }
    char *all = ok_len ? calloc(1, len + 1) : NULL;
    if (all) {
        size_t pos = 0;
        for (int i = 0; i < q->n; i++) {
            size_t sl = strlen(q->names[i]);
            memcpy(all + pos, q->names[i], sl);
            pos += sl;
            all[pos++] = '\n';
        }
        all[pos] = '\0';
    }
    jbyteArray nm = jbytes(env, all ? all : ""); free(all);
    jintArray of = (*env)->NewIntArray(env, q->n);
    if (of) (*env)->SetIntArrayRegion(env, of, 0, q->n, (const jint *)q->offered);
    q->pick = (*env)->CallStaticIntMethod(env, g_up_class, g_up_ask, nm, of, (jint)q->def);
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionDescribe(env); (*env)->ExceptionClear(env); fprintf(stderr, "[RED] [nxlaunch] user selector: UserPicker.ask threw: cancel\n"); q->pick = -1; }
    (*g_vm)->DetachCurrentThread(g_vm);
    return NULL;
}
static int user_select(void *ctx, const char *const *names, const int *offered, int n, int def) {
    (void)ctx; user_req q = {names, offered, n, def, -1};
    pthread_t t; int e = pthread_create(&t, NULL, user_select_thread, &q);
    if (e) { fprintf(stderr, "[RED] [nxlaunch] user selector: cannot start its thread: %s: cancel\n", strerror(e)); return -1; }
    pthread_join(t, NULL);
    return q.pick;
}
static void user_select_setup(JNIEnv *env) {
    if (!nxhost_user_select_callback) { fprintf(stderr, "[nxlaunch] user selector: not in this host (the preselected user)\n"); return; }
    jclass k = (*env)->FindClass(env, "dev/nxnative/android/UserPicker");
    jmethodID m = k ? (*env)->GetStaticMethodID(env, k, "ask", "([B[II)I") : NULL;
    if (!m || (!g_vm && (*env)->GetJavaVM(env, &g_vm) != JNI_OK)) { (*env)->ExceptionClear(env); fprintf(stderr, "[RED] [nxlaunch] user selector: no UserPicker.ask: the preselected user\n"); return; }
    g_up_class = (*env)->NewGlobalRef(env, k); g_up_ask = m;
    nxhost_user_select_callback(user_select, NULL);
}

// ---- The controller applet's join screen (nxhost_ctrl_callback): the host says when it opens and ends, from the guest thread that waits on it; CtrlScreen.changed shows or
// hides the screen on the UI thread and returns at once, on a thread of this shim attached for the call. The screen reads the state (Native.ctrlState) while it shows ----
static jclass g_cs_class; static jmethodID g_cs_changed;
static void *ctrl_thread(void *p) {
    JNIEnv *env = NULL; JavaVMAttachArgs a = {JNI_VERSION_1_6, "nxctrl", NULL};
    if ((*g_vm)->AttachCurrentThread(g_vm, &env, &a) != JNI_OK) { fprintf(stderr, "[RED] [nxlaunch] controller applet: cannot attach to the VM\n"); return NULL; }
    (*env)->CallStaticVoidMethod(env, g_cs_class, g_cs_changed, (jboolean)(p != NULL));
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionDescribe(env); (*env)->ExceptionClear(env); fprintf(stderr, "[RED] [nxlaunch] controller applet: CtrlScreen.changed threw\n"); }
    (*g_vm)->DetachCurrentThread(g_vm);
    return NULL;
}
static void ctrl_changed(void *ctx, int open) {
    (void)ctx; pthread_t t; int e = pthread_create(&t, NULL, ctrl_thread, open ? (void *)1 : NULL);
    if (e) { fprintf(stderr, "[RED] [nxlaunch] controller applet: cannot start its thread: %s: cancel\n", strerror(e)); if (open && nxhost_ctrl_button) nxhost_ctrl_button(0); return; }
    pthread_join(t, NULL);
}
static void ctrl_setup(JNIEnv *env) {
    if (!nxhost_ctrl_callback) { fprintf(stderr, "[nxlaunch] controller applet: not in this host (it answers at once)\n"); return; }
    jclass k = (*env)->FindClass(env, "dev/nxnative/android/CtrlScreen");
    jmethodID m = k ? (*env)->GetStaticMethodID(env, k, "changed", "(Z)V") : NULL;
    if (!m || (!g_vm && (*env)->GetJavaVM(env, &g_vm) != JNI_OK)) { (*env)->ExceptionClear(env); fprintf(stderr, "[RED] [nxlaunch] controller applet: no CtrlScreen.changed: it answers at once\n"); return; }
    g_cs_class = (*env)->NewGlobalRef(env, k); g_cs_changed = m;
    nxhost_ctrl_callback(ctrl_changed, NULL);
}
JNIEXPORT jbyteArray JNICALL Java_dev_nxnative_android_Native_ctrlState(JNIEnv *env, jclass cls) {   // UTF-8: the game's texts may hold any character
    (void)cls; char buf[2048] = "closed\n";
    if (nxhost_ctrl_state) nxhost_ctrl_state(buf, sizeof buf);
    return jbytes(env, buf);
}
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_ctrlButton(JNIEnv *env, jclass cls, jint what) { (void)env; (void)cls; if (nxhost_ctrl_button) nxhost_ctrl_button(what); }

// ---- A program switch (nxhost_program_callback; oe::ExecuteProgram, RequestToRelaunchApplication): ProgramSwitch.handoff writes the request and starts Home, which starts the
// game's screen again with that program once this process is gone; called the way the input box is (a thread of this shim attached for the call while the guest thread waits).
// The host ends when this returns ----
static jclass g_ps_class; static jmethodID g_ps_handoff;
typedef struct { int index, prev; unsigned users; const char *note; } prog_req;
static void *program_thread(void *p) {
    prog_req *q = p; JNIEnv *env = NULL; JavaVMAttachArgs a = {JNI_VERSION_1_6, "nxprogram", NULL};
    if ((*g_vm)->AttachCurrentThread(g_vm, &env, &a) != JNI_OK) { fprintf(stderr, "[RED] [nxlaunch] program switch: cannot attach to the VM\n"); return NULL; }
    jbyteArray note = q->note ? jbytes(env, q->note) : NULL;
    (*env)->CallStaticVoidMethod(env, g_ps_class, g_ps_handoff, (jint)q->index, (jint)q->prev, (jint)q->users, note);
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionDescribe(env); (*env)->ExceptionClear(env); fprintf(stderr, "[RED] [nxlaunch] program switch: ProgramSwitch.handoff threw\n"); }
    (*g_vm)->DetachCurrentThread(g_vm);
    return NULL;
}
static void program_handoff(void *ctx, int index, int prev, const char *note) {
    (void)ctx; prog_req q = {index, prev, nxhost_program_open_users ? nxhost_program_open_users() : 0, note}; pthread_t t;
    int e = pthread_create(&t, NULL, program_thread, &q);
    if (e) { fprintf(stderr, "[RED] [nxlaunch] program switch: cannot start its thread: %s\n", strerror(e)); return; }
    pthread_join(t, NULL);
}
static void program_setup(JNIEnv *env) {
    if (!nxhost_program_callback) { fprintf(stderr, "[nxlaunch] program switch: not in this host (a switch ends the game)\n"); return; }
    jclass k = (*env)->FindClass(env, "dev/nxnative/android/ProgramSwitch");
    jmethodID m = k ? (*env)->GetStaticMethodID(env, k, "handoff", "(III[B)V") : NULL;
    if (!m || (!g_vm && (*env)->GetJavaVM(env, &g_vm) != JNI_OK)) { (*env)->ExceptionClear(env); fprintf(stderr, "[RED] [nxlaunch] program switch: no ProgramSwitch.handoff: a switch ends the game\n"); return; }
    g_ps_class = (*env)->NewGlobalRef(env, k); g_ps_handoff = m;
    nxhost_program_callback(program_handoff, NULL);
}

// A surface can arrive while the readiness dialog is still up, before Native.start opens the log file and applies env.txt / env-<id>.txt (DM_VK_DRIVER, DM_VK_GPL,
// DM_VK_MESH, DM_VK_VALIDATE, ...). Hold the window here and hand it to nxhost_set_window only once Native.start has set the environment
static ANativeWindow *g_window;
static pthread_mutex_t g_win_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_win_ready;

// start(args, env, envLog, log path, cwd): args[0] is the program name (main.c reads args[1] as the pack folder), env is KEY=VALUE strings. 0 = started; the host runs on
JNIEXPORT jint JNICALL Java_dev_nxnative_android_Native_start(JNIEnv *env, jclass cls, jobjectArray args, jobjectArray envs, jobjectArray envLog, jstring log, jstring cwd) {
    (void)cls;
    if (atomic_exchange(&g_started, 1)) return -1;
    // every argument copied before anything is set: a missing one (args[1], the pack folder, is required), a null element, or a failed conversion or allocation refuses
    // the start, with no environment applied and no window handed over (-4 / -5 / -6: Native.startError); a JNI exception is cleared and becomes that code
    jni_strs av, ev, lv = {0, NULL}; char *lp = NULL, *wd = NULL;
    int rc = jni_strs_get(env, args, &av);
    if (!rc) rc = jni_strs_get(env, envs, &ev); else ev = (jni_strs){0, NULL};
    if (!rc) rc = jni_strs_get(env, envLog, &lv);
    if (!rc) rc = jni_str_dup(env, log, &lp);
    if (!rc) rc = jni_str_dup(env, cwd, &wd);
    if (!rc && (av.n < 2 || !av.v[1][0])) rc = JNI_STRS_NULL;
    if (rc) {
        if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
        jni_strs_free(&av); jni_strs_free(&ev); jni_strs_free(&lv); free(lp); free(wd);
        atomic_store(&g_started, 0);   // nothing was started: a later call may try again
        return rc == JNI_STRS_NULL ? -4 : rc == JNI_STRS_NOMEM ? -6 : -5;
    }
    int lr = log_open(lp); free(lp);
    if (lr) { jni_strs_free(&av); jni_strs_free(&ev); jni_strs_free(&lv); free(wd); return -2; }
    // the log, which players share, gets the build first (every log says which build it came from), then the launcher's echo of env (envLog: AdvancedSettings.envEcho),
    // never env's own values (addresses, names, paths): launch_log.h
    launch_log_build(stderr, &ev);
    for (int i = 0; i < ev.n; i++) {
        char *kv = ev.v[i], *eq = strchr(kv, '=');
        if (eq) { *eq = 0; setenv(kv, eq + 1, 1); }
    }
    launch_log_env(stderr, &lv);
    jni_strs_free(&ev); jni_strs_free(&lv);
    pthread_mutex_lock(&g_win_mu);
    g_win_ready = 1;
    if (g_window && nxhost_set_window) nxhost_set_window(g_window);
    pthread_mutex_unlock(&g_win_mu);
