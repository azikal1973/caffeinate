/*
 * caffeinate_win.c - macOS caffeinate(8) for Windows
 *
 *   caffeinate [-dilrsu] [-t timeout] [-w Process ID] [command arguments...]
 *
 * WHAT IT DOES
 *
 * The Windows counterpart of caffeinate.c: same options, same behaviour,
 * built with zig cc (or any mingw-w64 gcc/clang) into one .exe without DLLs
 * of its own. Option parsing and Apple's assertion types come from
 * caffeinate.h. Each assertion becomes a power request, the mechanism behind
 * "powercfg /requests":
 *
 *   -i  PreventUserIdleSystemSleep   -> PowerRequestSystemRequired
 *   -d  PreventUserIdleDisplaySleep  -> PowerRequestDisplayRequired: the
 *                                       screen stays on; SystemRequired too,
 *                                       as on the Mac and on Linux
 *   -s  PreventSystemSleep (AC only) -> PowerRequestSystemRequired, set only
 *                                       while on mains power
 *   -u  UserIsActive                 -> one injected input event (resets the
 *                                       idle timers, wakes the screen), then
 *                                       the same as -d
 *   -m  PreventDiskIdle              -> no counterpart; accepted, does nothing
 *
 * and two that Apple's tool does not have:
 *
 *   -l  PreventLidSleep              -> PowerRequestSystemRequired, and the
 *                                       power scheme set to "lid: do nothing,
 *                                       sleep: never" while caffeinate runs
 *   -r  PreventUpdateRestart         -> pauses Windows Update and keeps its
 *                                       active hours around the current time,
 *                                       so that it neither installs updates
 *                                       nor restarts; needs administrator
 *                                       rights and asks for them (UAC)
 *
 * DESIGN
 *
 * 1. A lock is a lease tied to a handle.
 *    A power request belongs to a kernel handle, and Windows drops it when
 *    the handle closes - at the latest when the process ends, even when it
 *    is killed. Correctness does not depend on cleanup code.
 *
 * 2. -r and -l are turned into leases although Windows offers none.
 *    Neither Windows Update nor the lid has a lock a process could hold, only
 *    settings, which outlive the process. Three things give them lease
 *    semantics (details in the section Leases):
 *      - the previous values are saved before the first change and put back
 *        when the lease ends, or by a later caffeinate if this one was killed
 *      - of several caffeinate, only the owner of a named mutex touches the
 *        settings; Windows hands the mutex to the next one waiting when the
 *        owner ends, even when it is killed
 *      - what a killed caffeinate leaves behind does not stay: the pause of
 *        -r expires on its own, and -l starts a guard process
 *
 * 3. One thread, one wait (reactor).
 *    main() waits in MsgWaitForMultipleObjects on an event that the console
 *    handler sets (Ctrl+C, window closed), on the watched process (-w, or
 *    the command), on a lease mutex while another caffeinate owns it, and
 *    on window messages (session end). All timers - -t, per-assertion
 *    expiry, the AC check for -s, the lease renewals - are absolute
 *    GetTickCount64() deadlines from which the wait timeout is derived. The
 *    console handler runs on a thread of its own, but only sets the event.
 *
 * 4. With a command, caffeinate starts it and waits for it.
 *    Windows has no exec(). The command gets the rest of caffeinate's command
 *    line exactly as typed, and caffeinate ends with its exit code. Ctrl+C
 *    and Ctrl+Break reach the command directly; caffeinate ignores them, as
 *    Apple's helper process ignores SIGINT and SIGQUIT.
 *
 * COMPATIBILITY WITH APPLE AND WITH THE LINUX VERSION
 *
 *   - options, messages and exit codes as in caffeinate.c, see caffeinate.h
 *   - ended by Ctrl+C or by closing its window, caffeinate exits with
 *     STATUS_CONTROL_C_EXIT, like any console program that Ctrl+C kills
 *   - a command that cannot be started: exit 127 if it does not exist, 126
 *     otherwise; a name without directory is looked up along PATH only, as
 *     PowerShell does, and without extension with those from PATHEXT, so
 *     "caffeinate npm run build" finds npm.cmd
 *
 * READING GUIDE
 *
 *   Assertions           per-assertion state
 *   Helpers              time, messages, error texts
 *   Power requests       create_one() and friends for -i -d -s -l -u
 *   Leases               -r and -l: settings, record, mutex, guard
 *   Asking for administrator rights   the elevated helper of -r
 *   Command              command line tail, program lookup, start
 *   main                 options, console events, event loop
 *
 * Messages for the user are in German, except those Apple's tool prints,
 * which are kept verbatim. CAFFEINATE_DEBUG=1 traces every step on stderr.
 */
#ifndef _WIN32_WINNT
# define _WIN32_WINNT 0x0A00	/* Windows 10 */
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <powrprof.h>
#include <sddl.h>
#include <shellapi.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>

#include "caffeinate.h"

#define AC_POLL_MS      5000	/* -s: interval of the power supply check */
#define PID_POLL_MS     1000	/* -w on a process we may not wait for: interval of the check */
#define LOST_RETRY_MS   60000	/* -r could not be renewed: retry this often */
#define FOREVER         (-1LL)	/* "no deadline", for every timestamp below */
#define MAX_TIMEOUT_S   3155760000ULL	/* 100 years; anything longer counts as infinite */
#define CMDLINE_MAX     32768	/* longest command line Windows accepts, in UTF-16 units */
#define TEXT_MAX        4096	/* longest text put_text() is given, in UTF-8 bytes */
_Static_assert(sizeof help_text <= TEXT_MAX, "the guide no longer fits put_text()");

/* Set by CAFFEINATE_DEBUG: trace every step on stderr */
static bool debug;

/* Debug trace in printf style; the newline is added by say() */
#define DBG(...) do { if (debug) say(__VA_ARGS__); } while (0)

/* ---------------------------------------------------------------- Assertions */

/*
 * The assertion types (A_*) and their names are in caffeinate.h. Each active
 * one owns a power request; -s sets it only while on mains power.
 */
struct assertion {
	bool active;		/* requested and not yet expired */
	long long expires;	/* now_ms() deadline, or FOREVER */
	HANDLE req;		/* power request, or NULL */
	POWER_REQUEST_TYPE type;	/* what req asks for */
	bool set;		/* the request is in force (always, except -s on battery) */
};

static struct assertion as[A_COUNT];	/* indexed by A_* */
static char details[160];		/* the "why" text powercfg /requests shows, UTF-8 */
static char reason[256];		/* why the last step failed, set by fail() */
static HANDLE stop_event;		/* set by ctrl_handler(): end caffeinate */

/* ---------------------------------------------------------------- Helpers */

/* Monotonic clock in milliseconds: the time base of every deadline in this file */
static long long now_ms(void)
{
	return (long long)GetTickCount64();
}

/* Deadline for a timeout given in seconds; 0 (or absurdly long) means none */
static long long expiry_after(long secs)
{
	if (secs <= 0 || (unsigned long long)secs > MAX_TIMEOUT_S)
		return FOREVER;
	return now_ms() + (long long)secs * 1000;
}

/* The earlier of two deadlines */
static long long earlier(long long a, long long b)
{
	return a == FOREVER ? b : b == FOREVER || a < b ? a : b;
}

/*
 * UTF-8 text to stderr or stdout. A console gets it as UTF-16, so umlauts come
 * out right whatever its code page; a file or pipe gets the UTF-8 bytes.
 */
static void put_text(bool err, const char *utf8)
{
	wchar_t wide[TEXT_MAX];
	FILE *f = err ? stderr : stdout;
	HANDLE h = GetStdHandle(err ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE);
	DWORD mode, done;

	fflush(f);
	if (h && h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode)) {
		int len = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wide, TEXT_MAX);
		if (len > 0 && WriteConsoleW(h, wide, (DWORD)len - 1, &done, NULL))
			return;
	}
	fputs(utf8, f);
}

/* Is stderr a console? (Git Bash's own window is a pipe, not a console) */
static bool at_terminal(void)
{
	DWORD mode;

	return GetConsoleMode(GetStdHandle(STD_ERROR_HANDLE), &mode) != 0;
}

/* One line on stderr, "caffeinate: " in front */
__attribute__((format(printf, 1, 2)))
static void say(const char *fmt, ...)
{
	char buf[1024];
	va_list ap;
	int n = snprintf(buf, sizeof buf, NAME ": ");

	va_start(ap, fmt);
	vsnprintf(buf + n, sizeof buf - (size_t)n - 1, fmt, ap);
	va_end(ap);
	strcat(buf, "\n");	/* the -1 above left room for it */
	put_text(true, buf);
}

/*
 * Windows' own text for error code err, in the user's language, as UTF-8
 * without the full stop and line break at the end. The buffer is static: use
 * the result before the next call.
 */
static const char *win_error(DWORD err)
{
	static char text[512];
	wchar_t wide[256];
	DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
	                         NULL, err, 0, wide, 256, NULL);

	while (n > 0 && wcschr(L"\r\n. ", wide[n - 1]))
		n--;
	wide[n] = L'\0';
	if (n == 0 || !WideCharToMultiByte(CP_UTF8, 0, wide, -1, text, sizeof text, NULL, NULL))
		snprintf(text, sizeof text, "Fehler %lu", (unsigned long)err);
	return text;
}

/* Remember why something failed, for the message to the user */
__attribute__((format(printf, 1, 2)))
static void fail(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(reason, sizeof reason, fmt, ap);
	va_end(ap);
	DBG("%s", reason);
}

/* UTF-16 to UTF-8, cut off if out is too small (the cut may split a character) */
static void to_utf8(const wchar_t *in, char *out, size_t max)
{
	int n = WideCharToMultiByte(CP_UTF8, 0, in, -1, out, (int)max, NULL, NULL);

	if (n == 0) {	/* too long: take what fits */
		n = WideCharToMultiByte(CP_UTF8, 0, in, (int)wcsnlen(in, max / 4), out, (int)max - 1, NULL, NULL);
		out[n] = '\0';
	}
}

/* ---------------------------------------------------------------- Power requests */

/* -s: on mains power, or unknown (a desktop without battery reports 1 or 255) */
static bool on_ac_power(void)
{
	SYSTEM_POWER_STATUS s;

	return !GetSystemPowerStatus(&s) || s.ACLineStatus != 0;
}

/*
 * -u: tell Windows that the user is active. A mouse move by 0 pixels counts
 * as input and moves nothing: it resets the idle timers that screen saver
 * and lock follow, and wakes the screen. Where input cannot be injected (lock
 * screen, an elevated window in front), SetThreadExecutionState at least
 * wakes the screen and resets the sleep timers.
 */
static void simulate_user_activity(void)
{
	INPUT in = { .type = INPUT_MOUSE };

	in.mi.dwFlags = MOUSEEVENTF_MOVE;
	if (SendInput(1, &in, sizeof in) != 1)
		DBG("SendInput: %s", win_error(GetLastError()));
	SetThreadExecutionState(ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
}

/* One type of the request: set it (on = true) or clear it; false with reason set on failure */
static bool request_type(HANDLE req, POWER_REQUEST_TYPE type, bool on)
{
	if (on ? PowerSetRequest(req, type) : PowerClearRequest(req, type))
		return true;
	fail("%s: %s", on ? "PowerSetRequest" : "PowerClearRequest", win_error(GetLastError()));
	return false;
}

/*
 * Put a's request in force (on = true) or suspend it. A display request keeps
 * the machine awake as well, as Apple's does.
 */
static bool request_set(struct assertion *a, bool on)
{
	if (!request_type(a->req, a->type, on) ||
	    (a->type == PowerRequestDisplayRequired && !request_type(a->req, PowerRequestSystemRequired, on)))
		return false;
	a->set = on;
	return true;
}

/*
 * -s: follow the power supply. Called every AC_POLL_MS; false if the request
 * could not be switched.
 */
static bool update_system_assertion(void)
{
	struct assertion *a = &as[A_SYSTEM];
	bool ac = on_ac_power();

	if (ac == a->set)
		return true;
	if (!request_set(a, ac))
		return false;
	DBG("%s: %s", type_name[A_SYSTEM], ac ? "am Netz, Sperre aktiv" : "Akkubetrieb, Sperre ausgesetzt");
	return true;
}

/*
 * Acquire what enforces assertion type: a power request with details[] as its
 * reason. Returns false if that failed; "reason" then says why.
 */
static bool create_one(int type)
{
	struct assertion *a = &as[type];
	wchar_t why[sizeof details];
	REASON_CONTEXT rc = {
		.Version = POWER_REQUEST_CONTEXT_VERSION,
		.Flags = POWER_REQUEST_CONTEXT_SIMPLE_STRING,
	};

	if (type == A_DISK)
		return true;	/* no counterpart on Windows: accepted, nothing to do */
	if (type == A_USER)
		simulate_user_activity();

	if (!MultiByteToWideChar(CP_UTF8, 0, details, -1, why, (int)(sizeof why / sizeof *why)))
		wcscpy(why, L"caffeinate");
	rc.Reason.SimpleReasonString = why;	/* copied by Windows */
	a->req = PowerCreateRequest(&rc);
	if (a->req == INVALID_HANDLE_VALUE) {
		a->req = NULL;
		fail("PowerCreateRequest: %s", win_error(GetLastError()));
		return false;
	}
	a->type = type == A_DISPLAY || type == A_USER ? PowerRequestDisplayRequired : PowerRequestSystemRequired;
	if (type == A_SYSTEM)
		return update_system_assertion();	/* on battery: accepted, takes effect on mains */
	return request_set(a, true);
}

/* Release one assertion: closing the handle ends its request */
static void release_one(int type)
{
	struct assertion *a = &as[type];

	if (!a->active)
		return;
	if (a->req) {
		if (a->set)
			request_set(a, false);
		CloseHandle(a->req);
	}
	a->req = NULL;
	a->active = a->set = false;
	DBG("%s freigegeben", type_name[type]);
}

/* ---------------------------------------------------------------- Leases: -r and -l */

/*
 * -r and -l have no lock to take: they change settings, which outlive the
 * process. Both treat that as a lease with an expiry and a record.
 *
 *   -r holds off restarts by Windows Update. It takes two settings in HKLM to
 *   cover both ways a restart comes about:
 *
 *   pause         The pause from Settings > Windows Update, up to
 *                 PAUSE_HOURS ahead and renewed every RENEW_MS. No new
 *                 update is installed, so none asks for a restart. The pause
 *                 runs out by itself: should caffeinate be killed, updates
 *                 resume after PAUSE_HOURS at the latest. A longer pause the
 *                 user set is left alone.
 *   active hours  An update that was installed before caffeinate started
 *                 restarts the machine outside the active hours. The policy
 *                 values keep them from the hour before now to 17 hours
 *                 ahead (Windows allows 18 at most), renewed with the pause,
 *                 so that now is never outside.
 *
 *   -l keeps the machine running with the lid closed. A power request does not
 *   do that, only the settings of the power scheme do: "when I close the lid:
 *   do nothing" and "sleep after: never", on mains and on battery. The second
 *   matters on a machine with Modern Standby, which on battery ends a power
 *   request five minutes after that timeout. The scheme that is active is
 *   looked at every LID_POLL_MS; after a switch to another one, the old one
 *   gets its values back and the new one is changed.
 *
 * Every change is recorded. Before caffeinate writes a value for the first
 * time, its previous value goes to the Original key of the record; each write
 * is announced under Pending and confirmed under Written, so that a kill at any
 * point leaves the value either untouched or known as caffeinate's. When the
 * lease ends, the values get their previous ones back, a group at a time, and
 * only if every value of the group still holds what caffeinate wrote; a group
 * that someone else has changed since is left alone. Such a change during the
 * lease is noticed at the next renewal, and caffeinate stops writing that
 * group. The record survives a killed caffeinate: the next caffeinate -r, or
 * for -l any next caffeinate, gives those values back first. -l also starts a
 * guard, see lid_guard_start().
 *
 * Several caffeinate with the same option share the lease through a named
 * mutex: its owner manages the settings, the others wait for it in the event
 * loop. When the owner ends - even when it is killed - Windows hands the mutex
 * to one of them, which takes over.
 *
 * At logoff, shutdown or restart, Windows ends a console program that uses
 * user32.dll (this one does, for SendInput) without a console event. A hidden
 * window receives WM_ENDSESSION instead, in time to give the values back. It
 * also learns of a resume from sleep and of a new time or time zone, after
 * which the leases are renewed at once.
 */

#define PAUSE_HOURS     24
#define RENEW_MS        (30 * 60 * 1000)	/* -r */
#define LID_POLL_MS     5000			/* -l */
#define POLICY_KEY      L"SOFTWARE\\Policies\\Microsoft\\Windows\\WindowsUpdate"
#define UX_KEY          L"SOFTWARE\\Microsoft\\WindowsUpdate\\UX\\Settings"
#define OWN_KEY         L"SOFTWARE\\caffeinate"
#define UPDATE_STORE    OWN_KEY L"\\UpdateLease"	/* in HKLM */
#define LID_STORE       OWN_KEY L"\\LidLease"		/* in HKCU: -l needs no rights */
#define UPDATE_MUTEX    L"Global\\caffeinate-update-lease"
#define UPDATE_MUTEX_SD L"D:P(A;;GA;;;BA)(A;;GA;;;SY)"	/* only administrators and SYSTEM may open it */
#define LID_MUTEX       L"Global\\caffeinate-lid-lease"
#define LID_MUTEX_SD    L"D:P(A;;GA;;;AU)(A;;GA;;;SY)"	/* the power settings are the machine's */
#define UPDATE_NAME     "PreventUpdateRestart"
#define GUARD_ARG       "--lid-guard"

/* The settings of the power scheme that -l changes (powercfg /aliases) */
static const GUID sub_buttons =		/* SUB_BUTTONS */
	{ 0x4f971e89, 0xeebd, 0x4455, { 0xa8, 0xde, 0x9e, 0x59, 0x04, 0x0e, 0x73, 0x47 } };
static const GUID lid_action =		/* LIDACTION; 0 = do nothing */
	{ 0x5ca83367, 0x6e45, 0x459f, { 0xa2, 0x7b, 0x47, 0x6b, 0x1d, 0x01, 0xc9, 0x36 } };
static const GUID sub_sleep =		/* SUB_SLEEP */
	{ 0x238c9fa8, 0x0aad, 0x41ed, { 0x83, 0xf4, 0x97, 0xbe, 0x24, 0x2c, 0x8f, 0x20 } };
static const GUID standby_idle =	/* STANDBYIDLE, seconds; 0 = never */
	{ 0x29f6c1db, 0x86da, 0x48c5, { 0x9f, 0xdb, 0xf2, 0xb6, 0x7b, 0x1f, 0x44, 0xda } };

/*
 * A value a lease changes: a registry value in HKLM (key), or else one index of
 * a setting in the lease's power scheme. name is what the record calls it.
 */
struct target {
	const wchar_t *name;
	const wchar_t *key;
	const GUID *subgroup, *setting;
	bool ac;		/* the index for mains power, else the one for battery */
};

/* Values that only work together; each group is given back as a whole */
struct group {
	int first, last;
	const char *what;	/* for messages */
};

enum { V_SET_ACTIVE, V_ACTIVE_START, V_ACTIVE_END,
       V_PAUSE_START, V_PAUSE_EXPIRY, V_FEATURE_START, V_FEATURE_END,
       V_QUALITY_START, V_QUALITY_END, V_COUNT };
enum { L_LID_AC, L_LID_DC, L_IDLE_AC, L_IDLE_DC, L_COUNT };
enum { G_ACTIVE_HOURS, G_PAUSE, G_COUNT };

#define LEASE_VALUES    V_COUNT		/* the larger of the two tables */
#define LEASE_GROUPS    L_COUNT
_Static_assert((int)L_COUNT <= LEASE_VALUES && (int)G_COUNT <= LEASE_GROUPS, "lease tables");

static const struct target update_value[V_COUNT] = {
	{ L"SetActiveHours", POLICY_KEY, NULL, NULL, false },
	{ L"ActiveHoursStart", POLICY_KEY, NULL, NULL, false },
	{ L"ActiveHoursEnd", POLICY_KEY, NULL, NULL, false },
	{ L"PauseUpdatesStartTime", UX_KEY, NULL, NULL, false },
	{ L"PauseUpdatesExpiryTime", UX_KEY, NULL, NULL, false },
	{ L"PauseFeatureUpdatesStartTime", UX_KEY, NULL, NULL, false },
	{ L"PauseFeatureUpdatesEndTime", UX_KEY, NULL, NULL, false },
	{ L"PauseQualityUpdatesStartTime", UX_KEY, NULL, NULL, false },
	{ L"PauseQualityUpdatesEndTime", UX_KEY, NULL, NULL, false },
};

static const struct group update_group[G_COUNT] = {
	{ V_SET_ACTIVE, V_ACTIVE_END, "Die Nutzungszeit" },
	{ V_PAUSE_START, V_QUALITY_END, "Die Pause" },
};

static const struct target lid_value[L_COUNT] = {
	{ L"LidActionAC", NULL, &sub_buttons, &lid_action, true },
	{ L"LidActionDC", NULL, &sub_buttons, &lid_action, false },
	{ L"SleepAfterAC", NULL, &sub_sleep, &standby_idle, true },
	{ L"SleepAfterDC", NULL, &sub_sleep, &standby_idle, false },
};

/* each value of -l stands for itself */
static const struct group lid_group[L_COUNT] = {
	{ L_LID_AC, L_LID_AC, "Die Deckel-Einstellung am Netzteil" },
	{ L_LID_DC, L_LID_DC, "Die Deckel-Einstellung im Akkubetrieb" },
	{ L_IDLE_AC, L_IDLE_AC, "Die Standby-Zeit am Netzteil" },
	{ L_IDLE_DC, L_IDLE_DC, "Die Standby-Zeit im Akkubetrieb" },
};

/* A registry value, or its absence */
struct reg_value {
	bool present;
	DWORD type, size;
	BYTE data[256];
};

struct lease;

/* What tells the two leases apart */
struct lease_kind {
	const char *name, *flag;	/* "PreventUpdateRestart", "-r" */
	const char *holds;		/* what another caffeinate with the flag holds already */
	HKEY root;			/* the record lives there */
	const wchar_t *store, *orig, *written, *pending;
	const wchar_t *mutex, *mutex_sd;
	const struct target *value;
	const struct group *group;
	int ngroups;
	long long renew_ms;
	bool (*renew)(struct lease *);
	const wchar_t *created;		/* key of others we may have created: deleted if empty */
	bool admin;			/* needs administrator rights */
};

struct lease {
	const struct lease_kind *kind;
	bool want;		/* the option was given and has not expired */
	bool owner;		/* this process owns the mutex ... */
	bool taken;		/* ... and has cleared up after its predecessor */
	bool saved[LEASE_VALUES];	/* the original of the value is in the record */
	bool left[LEASE_GROUPS];	/* the group was changed from outside: no longer written */
	bool lost;		/* the last renewal failed; reported once */
	bool applied;		/* -l: scheme holds what we wrote */
	GUID scheme;		/* -l: the power scheme the record is about */
	long long expires;	/* end of the lease (-t), or FOREVER */
	long long renew_at;	/* next renewal, while owner */
	HANDLE mutex;
};

/* Read root\sub\name; a missing key or value is no error, just absent */
static bool reg_get(HKEY root, const wchar_t *sub, const wchar_t *name, struct reg_value *v)
{
	v->size = sizeof v->data;
	LSTATUS e = RegGetValueW(root, sub, name,
	                         RRF_RT_ANY | RRF_NOEXPAND | RRF_SUBKEY_WOW6464KEY,
	                         &v->type, v->data, &v->size);

	v->present = e == ERROR_SUCCESS;
	if (e == ERROR_SUCCESS || e == ERROR_FILE_NOT_FOUND)
		return true;
	fail("Registry %ls\\%ls: %s", sub, name, win_error((DWORD)e));
	return false;
}

/* Write root\sub\name, or delete it if v is absent */
static bool reg_put(HKEY root, const wchar_t *sub, const wchar_t *name, const struct reg_value *v)
{
	HKEY k;
	LSTATUS e;

	if (v->present) {
		e = RegCreateKeyExW(root, sub, 0, NULL, 0,
		                    KEY_SET_VALUE | KEY_WOW64_64KEY, NULL, &k, NULL);
		if (e == ERROR_SUCCESS) {
			e = RegSetValueExW(k, name, 0, v->type, v->data, v->size);
			RegCloseKey(k);
		}
	} else {
		e = RegOpenKeyExW(root, sub, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &k);
		if (e == ERROR_SUCCESS) {
			e = RegDeleteValueW(k, name);
			RegCloseKey(k);
		}
		if (e == ERROR_FILE_NOT_FOUND)
			e = ERROR_SUCCESS;	/* already gone */
	}
	if (e == ERROR_SUCCESS)
		return true;
	fail("Registry %ls\\%ls: %s", sub, name, win_error((DWORD)e));
	return false;
}

static bool reg_equal(const struct reg_value *a, const struct reg_value *b)
{
	if (!a->present || !b->present)
		return a->present == b->present;
	return a->type == b->type && a->size == b->size && !memcmp(a->data, b->data, a->size);
}

static void reg_dword(struct reg_value *v, DWORD d)
{
	v->present = true;
	v->type = REG_DWORD;
	v->size = sizeof d;
	memcpy(v->data, &d, sizeof d);
}

/* A REG_SZ from ASCII text */
static void reg_ascii(struct reg_value *v, const char *s)
{
	size_t n = strlen(s);
	wchar_t *w = (wchar_t *)(void *)v->data;

	if (n >= sizeof v->data / sizeof *w)
		n = sizeof v->data / sizeof *w - 1;
	for (size_t i = 0; i < n; i++)
		w[i] = (unsigned char)s[i];
	w[n] = L'\0';
	v->present = true;
	v->type = REG_SZ;
	v->size = (DWORD)((n + 1) * sizeof *w);
}

/* Delete a key of our own with everything below it */
static bool reg_drop(HKEY root, const wchar_t *sub)
{
	HKEY k;
	LSTATUS e = RegOpenKeyExW(root, sub, 0, DELETE | KEY_ALL_ACCESS | KEY_WOW64_64KEY, &k);

	if (e == ERROR_FILE_NOT_FOUND)
		return true;
	if (e == ERROR_SUCCESS) {
		e = RegDeleteTreeW(k, NULL);
		RegCloseKey(k);
	}
	if (e == ERROR_SUCCESS)
		e = RegDeleteKeyExW(root, sub, KEY_WOW64_64KEY, 0);
	if (e == ERROR_SUCCESS || e == ERROR_FILE_NOT_FOUND)
		return true;
	fail("Registry %ls: %s", sub, win_error((DWORD)e));
	return false;
}

/* Delete sub if nothing is left in it; anything else stays as it is */
static void reg_drop_if_empty(HKEY root, const wchar_t *sub)
{
	HKEY k;
	DWORD subkeys, values;

	if (RegOpenKeyExW(root, sub, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &k) != ERROR_SUCCESS)
		return;
	LSTATUS e = RegQueryInfoKeyW(k, NULL, NULL, NULL, &subkeys, NULL, NULL, &values,
	                             NULL, NULL, NULL, NULL);
	RegCloseKey(k);
	if (e == ERROR_SUCCESS && subkeys == 0 && values == 0)
		RegDeleteKeyExW(root, sub, KEY_WOW64_64KEY, 0);
}

/* The power scheme that is in force now */
static bool active_scheme(GUID *out)
{
	GUID *p = NULL;
	DWORD e = PowerGetActiveScheme(NULL, &p);

	if (e != ERROR_SUCCESS || !p) {
		fail("PowerGetActiveScheme: %s", win_error(e));
		return false;
	}
	*out = *p;
	LocalFree(p);
	return true;
}

/* A failed write of a power setting, in words the user can act on */
static bool power_failed(const char *call, DWORD e)
{
	if (e == ERROR_ACCESS_DENIED)
		fail("Die Energie-Einstellungen lassen sich nicht ändern (Terminal als Administrator starten)");
	else
		fail("%s: %s", call, win_error(e));
	return false;
}

/* The current value i of a lease; a setting of a deleted power scheme is absent */
static bool target_get(const struct lease *l, int i, struct reg_value *v)
{
	const struct target *t = &l->kind->value[i];
	DWORD index = 0, e;

	if (t->key)
		return reg_get(HKEY_LOCAL_MACHINE, t->key, t->name, v);
	e = (t->ac ? PowerReadACValueIndex : PowerReadDCValueIndex)(NULL, &l->scheme, t->subgroup,
	                                                            t->setting, &index);
	if (e == ERROR_FILE_NOT_FOUND) {
		v->present = false;
		return true;
	}
	if (e != ERROR_SUCCESS)
		return power_failed("PowerReadValueIndex", e);
	reg_dword(v, index);
	return true;
}

/* Write value i of a lease; a power setting takes effect at once */
static bool target_put(const struct lease *l, int i, const struct reg_value *v)
{
	const struct target *t = &l->kind->value[i];
	DWORD index, e;
	GUID now;

	if (t->key)
		return reg_put(HKEY_LOCAL_MACHINE, t->key, t->name, v);
	if (!v->present)
		return true;	/* a setting that did not exist: nothing to write */
	memcpy(&index, v->data, sizeof index);
	e = (t->ac ? PowerWriteACValueIndex : PowerWriteDCValueIndex)(NULL, &l->scheme, t->subgroup,
	                                                              t->setting, index);
	if (e != ERROR_SUCCESS)
		return power_failed("PowerWriteValueIndex", e);
	/* activating the active scheme again is how a change takes effect */
	if (!active_scheme(&now))
		return false;
	e = PowerSetActiveScheme(NULL, &now);
	return e == ERROR_SUCCESS || power_failed("PowerSetActiveScheme", e);
}

/* The power scheme the record is about: none in it, then l->scheme stays */
static bool scheme_load(struct lease *l)
{
	struct reg_value v;

	if (!reg_get(l->kind->root, l->kind->store, L"Scheme", &v))
		return false;
	if (v.present && v.type == REG_BINARY && v.size == sizeof l->scheme)
		memcpy(&l->scheme, v.data, sizeof l->scheme);
	return true;
}

static bool scheme_store(struct lease *l, const GUID *scheme)
{
	struct reg_value v = { .present = true, .type = REG_BINARY, .size = sizeof *scheme };

	memcpy(v.data, scheme, sizeof *scheme);
	l->scheme = *scheme;
	return reg_put(l->kind->root, l->kind->store, L"Scheme", &v);
}

/*
 * Set value i and record it. Before the first write, the original goes to the
 * record, a value that did not exist as REG_NONE without data. The write itself
 * is announced under Pending and confirmed under Written: killed at any point
 * in between, the value holds either what it held before or what the record
 * names.
 */
static bool lease_put(struct lease *l, int i, const struct reg_value *v)
{
	const struct lease_kind *k = l->kind;
	const wchar_t *name = k->value[i].name;
	struct reg_value orig, gone = { .present = false };

	if (!l->saved[i]) {
		if (!target_get(l, i, &orig))
			return false;
		if (!orig.present) {
			orig.present = true;
			orig.type = REG_NONE;
			orig.size = 0;
		}
		if (!reg_put(k->root, k->orig, name, &orig))
			return false;
		l->saved[i] = true;
	}
	return reg_put(k->root, k->pending, name, v) && target_put(l, i, v) &&
	       reg_put(k->root, k->written, name, v) && reg_put(k->root, k->pending, name, &gone);
}

/* The original of value i from the record, absent if it did not exist; *recorded false if there is none */
static bool orig_get(const struct lease *l, int i, struct reg_value *v, bool *recorded)
{
	if (!reg_get(l->kind->root, l->kind->orig, l->kind->value[i].name, v))
		return false;
	*recorded = v->present;
	if (v->present && v->type == REG_NONE && v->size == 0)
		v->present = false;
	return true;
}

/*
 * What the record says about value i: *touched if caffeinate wrote it (or
 * was about to), *ours if it still holds what caffeinate wrote or was about
 * to write. When giving back (restoring), its original counts as well: a
 * give-back that broke off. Without a recorded original it is never ours:
 * there is nothing to give back.
 */
static bool value_state(const struct lease *l, int i, bool restoring, bool *touched, bool *ours)
{
	struct reg_value written, pending, orig, now;
	const wchar_t *name = l->kind->value[i].name;
	bool recorded;

	*touched = *ours = false;
	if (!reg_get(l->kind->root, l->kind->written, name, &written) ||
	    !reg_get(l->kind->root, l->kind->pending, name, &pending))
		return false;
	*touched = written.present || pending.present;
	if (!*touched)
		return true;
	if (!target_get(l, i, &now) || !orig_get(l, i, &orig, &recorded))
		return false;
	*ours = recorded && ((written.present && reg_equal(&now, &written)) ||
	                     (pending.present && reg_equal(&now, &pending)) ||
	                     (restoring && reg_equal(&now, &orig)));
	return true;
}

/*
 * The state of group g: *any if caffeinate wrote one of its values, *changed
 * if one of those no longer holds what caffeinate wrote - someone else has
 * changed the group since.
 */
static bool group_state(const struct lease *l, int g, bool restoring, bool touched[LEASE_VALUES],
                        bool ours[LEASE_VALUES], bool *any, bool *changed)
{
	*any = *changed = false;
	for (int i = l->kind->group[g].first; i <= l->kind->group[g].last; i++) {
		if (!value_state(l, i, restoring, &touched[i], &ours[i]))
			return false;
		*any |= touched[i];
		*changed |= touched[i] && !ours[i];
	}
	return true;
}

/*
 * Give group g its originals back if every value of it that caffeinate wrote
 * still holds what it wrote; a group that someone else has changed since
 * stays as it is. Either way the record of the group is cleared. restoring:
 * see value_state(); false while the lease runs.
 */
static bool give_back_group(struct lease *l, int g, bool restoring)
{
	const struct lease_kind *k = l->kind;
	int first = k->group[g].first, last = k->group[g].last;
	bool touched[LEASE_VALUES], ours[LEASE_VALUES], any, changed, recorded;
	struct reg_value orig, now, gone = { .present = false };

	if (!group_state(l, g, restoring, touched, ours, &any, &changed))
		return false;
	if (!any)
		return true;
	if (changed)
		DBG("%s wurde inzwischen geändert und bleibt so", k->group[g].what);
	for (int i = first; i <= last && !changed; i++) {
		if (!touched[i])
			continue;
		if (!orig_get(l, i, &orig, &recorded) || !target_get(l, i, &now))
			return false;
		/* a write that never happened - refused, say - needs none either */
		if (!reg_equal(&now, &orig) && !target_put(l, i, &orig))
			return false;
	}
	/* Only now, and the changed values last: until then a kill leaves a
	 * record that still shows the group as changed */
	for (int pass = 0; pass < 2; pass++) {
		for (int i = first; i <= last; i++) {
			if ((!touched[i] || ours[i]) != (pass == 0))
				continue;
			if (!reg_put(k->root, k->written, k->value[i].name, &gone) ||
			    !reg_put(k->root, k->pending, k->value[i].name, &gone))
				return false;
		}
	}
	return true;
}

/*
 * Put back everything the record says caffeinate changed, then delete the
 * record. If a group fails, the record stays for the next caffeinate.
 */
static bool give_back_all(struct lease *l)
{
	const struct lease_kind *k = l->kind;
	bool ok = true;

	l->applied = false;
	if (!scheme_load(l))
		return false;
	for (int g = 0; g < k->ngroups; g++)
		ok &= give_back_group(l, g, true);
	if (!ok)
		return false;
	if (k->created)
		reg_drop_if_empty(k->root, k->created);	/* caffeinate may have created it */
	if (!reg_drop(k->root, k->store))
		return false;
	reg_drop_if_empty(k->root, OWN_KEY);
	memset(l->saved, 0, sizeof l->saved);
	return true;
}

/*
 * A group changed from outside while the lease runs - an administrator set
 * the active hours, the user resumed updates or chose another lid action - is
 * left to whoever changed it: caffeinate clears its record of the group and
 * writes it no more.
 */
static bool leave_changed_groups(struct lease *l)
{
	bool touched[LEASE_VALUES], ours[LEASE_VALUES], any, changed;

	for (int g = 0; g < l->kind->ngroups; g++) {
		if (l->left[g])
			continue;
		if (!group_state(l, g, false, touched, ours, &any, &changed))
			return false;
		if (!changed)
			continue;
		if (!give_back_group(l, g, false))
			return false;
		l->left[g] = true;
		say("%s: %s wurde von außen geändert, caffeinate lässt sie ab jetzt so", l->kind->name,
		    l->kind->group[g].what);
	}
	return true;
}

/* Comparable number from a timestamp as Settings writes it (2026-02-18T18:04:54Z); 0 if unreadable */
static unsigned long long stamp_value(const struct reg_value *v)
{
	char text[32];
	const wchar_t *w = (const wchar_t *)(const void *)v->data;
	unsigned y, mo, d, h, mi, s;
	size_t n = 0;

	if (!v->present || v->type != REG_SZ)
		return 0;
	for (; n < sizeof text - 1 && n < v->size / sizeof *w && w[n] && w[n] < 0x80; n++)
		text[n] = (char)w[n];
	text[n] = '\0';
	if (sscanf(text, "%4u-%2u-%2uT%2u:%2u:%2u", &y, &mo, &d, &h, &mi, &s) != 6)
		return 0;
	return ((((y * 100ULL + mo) * 100 + d) * 100 + h) * 100 + mi) * 100 + s;
}

/* UTC now plus hours, in the form Settings writes */
static void utc_stamp(unsigned hours, char *out, size_t max)
{
	FILETIME ft;
	ULARGE_INTEGER t;
	SYSTEMTIME st;

	GetSystemTimeAsFileTime(&ft);
	t.LowPart = ft.dwLowDateTime;
	t.HighPart = ft.dwHighDateTime;
	t.QuadPart += hours * 36000000000ULL;	/* in 100 ns */
	ft.dwLowDateTime = t.LowPart;
	ft.dwHighDateTime = t.HighPart;
	FileTimeToSystemTime(&ft, &st);
	snprintf(out, max, "%04u-%02u-%02uT%02u:%02u:%02uZ", (unsigned)st.wYear, (unsigned)st.wMonth,
	         (unsigned)st.wDay, (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond);
}

/* Active hours from the hour before now to 17 hours ahead */
static bool renew_active_hours(struct lease *l)
{
	struct reg_value v;
	SYSTEMTIME local;

	GetLocalTime(&local);
	reg_dword(&v, 1);
	if (!lease_put(l, V_SET_ACTIVE, &v))
		return false;
	reg_dword(&v, (local.wHour + 23u) % 24);
	if (!lease_put(l, V_ACTIVE_START, &v))
		return false;
	reg_dword(&v, (local.wHour + 17u) % 24);
	if (!lease_put(l, V_ACTIVE_END, &v))
		return false;
	DBG("%s: Nutzungszeit %u-%u Uhr", UPDATE_NAME, (local.wHour + 23u) % 24, (local.wHour + 17u) % 24);
	return true;
}

/* The pause until PAUSE_HOURS from now, unless the user's own lasts longer */
static bool renew_pause(struct lease *l)
{
	struct reg_value start, end, current;
	char text[32];

	utc_stamp(0, text, sizeof text);
	reg_ascii(&start, text);
	utc_stamp(PAUSE_HOURS, text, sizeof text);
	reg_ascii(&end, text);
	if (!target_get(l, V_PAUSE_EXPIRY, &current))
		return false;
	if (stamp_value(&current) > stamp_value(&end)) {
		DBG("Windows Update ist schon länger pausiert, die Pause bleibt so");
		return true;
	}
	for (int i = V_PAUSE_START; i <= V_QUALITY_END; i += 2)
		if (!lease_put(l, i, &start) || !lease_put(l, i + 1, &end))
			return false;
	DBG("%s: Pause bis %s", UPDATE_NAME, text);
	return true;
}

/* -r: apply the lease once more, to the groups nobody else has taken over */
static bool renew_update(struct lease *l)
{
	if (!l->left[G_ACTIVE_HOURS] && !renew_active_hours(l))
		return false;
	return l->left[G_PAUSE] || renew_pause(l);
}

/*
 * -l: nothing to do while the changed scheme is still the active one. At first,
 * and after a switch to another scheme: give the old one back, change this one.
 */
static bool renew_lid(struct lease *l)
{
	struct reg_value never, current;
	GUID now;

	if (!active_scheme(&now))
		return false;
	if (l->applied && !memcmp(&now, &l->scheme, sizeof now))
		return true;
	if (!give_back_all(l) || !scheme_store(l, &now))
		return false;
	memset(l->left, 0, sizeof l->left);
	reg_dword(&never, 0);	/* "do nothing" and "never" are both 0 */
	for (int i = 0; i < L_COUNT; i++) {
		if (!target_get(l, i, &current))
			return false;
		/* a setting this machine does not have could not be given back */
		if (current.present && !lease_put(l, i, &never))
			return false;
	}
	l->applied = true;
	DBG("%s: Zuklappen und Standby-Zeit sind abgestellt", l->kind->name);
	return true;
}

static const struct lease_kind update_kind = {
	.name = UPDATE_NAME, .flag = "-r", .holds = "hält Windows Update schon auf",
	.root = HKEY_LOCAL_MACHINE,
	.store = UPDATE_STORE, .orig = UPDATE_STORE L"\\Original",
	.written = UPDATE_STORE L"\\Written", .pending = UPDATE_STORE L"\\Pending",
	.mutex = UPDATE_MUTEX, .mutex_sd = UPDATE_MUTEX_SD,
	.value = update_value, .group = update_group, .ngroups = G_COUNT,
	.renew_ms = RENEW_MS, .renew = renew_update,
	.created = POLICY_KEY, .admin = true,
};

static const struct lease_kind lid_kind = {
	.name = "PreventLidSleep", .flag = "-l", .holds = "hat das Zuklappen schon abgestellt",
	.root = HKEY_CURRENT_USER,
	.store = LID_STORE, .orig = LID_STORE L"\\Original",
	.written = LID_STORE L"\\Written", .pending = LID_STORE L"\\Pending",
	.mutex = LID_MUTEX, .mutex_sd = LID_MUTEX_SD,
	.value = lid_value, .group = lid_group, .ngroups = L_COUNT,
	.renew_ms = LID_POLL_MS, .renew = renew_lid,
};

enum { K_LID, K_UPDATE, K_COUNT };

static struct lease lease[K_COUNT] = {
	[K_LID] = { .kind = &lid_kind },
	[K_UPDATE] = { .kind = &update_kind },
};

/* Apply the lease once more, leaving alone what someone else has changed */
static bool lease_renew(struct lease *l)
{
	return leave_changed_groups(l) && l->kind->renew(l);
}

/*
 * Become the one that manages the settings: first give back what a killed
 * caffeinate left behind, then apply the lease.
 */
static bool lease_take(struct lease *l)
{
	if (!give_back_all(l))
		return false;
	l->taken = true;
	return lease_renew(l);
}

/* Renew the lease when due; a failure is reported once and retried every LOST_RETRY_MS */
static void lease_tick(struct lease *l)
{
	bool ok = l->taken ? lease_renew(l) : lease_take(l);

	if (ok) {
		if (l->lost)
			say("%s: Sperre wieder angelegt", l->kind->name);
		l->lost = false;
		l->renew_at = now_ms() + l->kind->renew_ms;
		return;
	}
	if (!l->lost)
		say("%s: Sperre verloren: %s; neuer Versuch jede Minute", l->kind->name, reason);
	l->lost = true;
	l->renew_at = now_ms() + LOST_RETRY_MS;
}

/* The mutex became ours: another caffeinate ended (or there was none) */
static void lease_owned(struct lease *l)
{
	l->owner = true;
	l->renew_at = now_ms();
	DBG("%s: wird von diesem caffeinate gehalten", l->kind->name);
}

/* Put the security descriptor sddl into sa, to be freed with LocalFree(); false with reason set */
static bool security_from(const wchar_t *sddl, SECURITY_ATTRIBUTES *sa)
{
	if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1,
	                                                         &sa->lpSecurityDescriptor, NULL))
		return true;
	fail("Sicherheitsbeschreibung: %s", win_error(GetLastError()));
	return false;
}

/* Open or create the mutex of a lease; NULL with reason set */
static HANDLE lease_mutex(const struct lease_kind *k)
{
	SECURITY_ATTRIBUTES sa = { .nLength = sizeof sa };

	if (!security_from(k->mutex_sd, &sa))
		return NULL;
	HANDLE m = CreateMutexW(&sa, FALSE, k->mutex);
	DWORD err = GetLastError();
	LocalFree(sa.lpSecurityDescriptor);
	if (!m)
		fail("CreateMutex: %s", win_error(err));
	return m;
}

/* -r writes to HKLM, which takes administrator rights: say so right away */
static bool admin_rights(void)
{
	HKEY k;
	LSTATUS e = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE", 0, KEY_CREATE_SUB_KEY | KEY_WOW64_64KEY, &k);

	if (e == ERROR_ACCESS_DENIED) {
		fail("Windows Update lässt sich nur mit Administratorrechten aufhalten (Terminal als Administrator starten)");
		return false;
	}
	if (e != ERROR_SUCCESS) {
		fail("Registry HKLM\\SOFTWARE: %s", win_error((DWORD)e));
		return false;
	}
	RegCloseKey(k);
	return true;
}

/*
 * Start a lease. If another caffeinate with the same option holds it already,
 * this one waits in the event loop to take over.
 */
static bool lease_create(struct lease *l, long long expires)
{
	if (l->kind->admin && !admin_rights())
		return false;
	l->mutex = lease_mutex(l->kind);
	if (!l->mutex)
		return false;
	l->want = true;
	l->expires = expires;
	switch (WaitForSingleObject(l->mutex, 0)) {
	case WAIT_OBJECT_0:
	case WAIT_ABANDONED:	/* its last owner was killed */
		lease_owned(l);
		if (!lease_take(l))
			return false;
		l->renew_at = now_ms() + l->kind->renew_ms;
		return true;
	case WAIT_TIMEOUT:
		say("%s: ein anderes caffeinate %s %s; übernehme, wenn es endet", l->kind->name,
		    l->kind->flag, l->kind->holds);
		return true;
	default:
		fail("WaitForSingleObject: %s", win_error(GetLastError()));
		return false;
	}
}

/* End a lease: give the values back and hand the mutex on. Safe to call twice. */
static void lease_end(struct lease *l)
{
	if (l->owner) {
		/* even if not yet taken: what a killed predecessor left behind */
		if (!give_back_all(l))
			say("%s: alte Einstellungen nicht vollständig zurückgesetzt: %s; "
			    "das nächste caffeinate %s holt es nach", l->kind->name, reason, l->kind->flag);
		ReleaseMutex(l->mutex);
	}
	if (l->mutex)
		CloseHandle(l->mutex);
	if (l->want)
		DBG("%s freigegeben", l->kind->name);
	l->mutex = NULL;
	l->want = l->owner = l->taken = l->lost = false;
	memset(l->left, 0, sizeof l->left);
}

/*
 * A caffeinate -l that was killed left the lid doing nothing: a laptop in a bag
 * would keep running. Unless another caffeinate -l holds the lease, give the
 * settings back now.
 */
static void lid_recover(void)
{
	struct lease *l = &lease[K_LID];
	HKEY k;

	if (RegOpenKeyExW(l->kind->root, l->kind->store, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS)
		return;		/* nothing left behind: the usual case */
	RegCloseKey(k);
	HANDLE m = lease_mutex(l->kind);
	if (!m)
		return;
	DWORD r = WaitForSingleObject(m, 0);
	if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED) {
		if (give_back_all(l))
			say("%s: Einstellungen eines abgebrochenen caffeinate -l zurückgesetzt", l->kind->name);
		else
			say("%s: alte Einstellungen nicht zurückgesetzt: %s", l->kind->name, reason);
		ReleaseMutex(m);
	}
	CloseHandle(m);
}

/* What the guard does: wait for caffeinate pid to end, then give back what it may have left */
static int lid_guard(DWORD pid)
{
	HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);

	if (p) {
		WaitForSingleObject(p, INFINITE);
		CloseHandle(p);
	}
	lid_recover();
	return EXIT_SUCCESS;
}

/*
 * Nothing in Windows gives a setting back when a process is killed. A second,
 * detached caffeinate therefore waits for this one to end and does it then.
 * It inherits no handle, so it holds nobody's pipe open. Should it be missing
 * or killed as well, the next caffeinate does it.
 */
static void lid_guard_start(void)
{
	static wchar_t exe[CMDLINE_MAX], line[CMDLINE_MAX], home[MAX_PATH];
	STARTUPINFOW si = { .cb = sizeof si };
	PROCESS_INFORMATION pi;
	DWORD flags = DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP;
	DWORD n = GetModuleFileNameW(NULL, exe, CMDLINE_MAX);
	UINT h = GetSystemDirectoryW(home, MAX_PATH);	/* holds no directory of the user busy */

	if (n == 0 || n >= CMDLINE_MAX || h == 0 || h >= MAX_PATH ||
	    _snwprintf(line, CMDLINE_MAX, L"\"%ls\" " TEXT(GUARD_ARG) L" %lu", exe,
	               (unsigned long)GetCurrentProcessId()) < 0) {
		DBG("Wächter: Pfad zu lang");
		return;
	}
	line[CMDLINE_MAX - 1] = L'\0';
	/* leave a job that would end its processes together, where that is allowed */
	BOOL ok = CreateProcessW(exe, line, NULL, NULL, FALSE, flags | CREATE_BREAKAWAY_FROM_JOB,
	                         NULL, home, &si, &pi);
	if (!ok && GetLastError() == ERROR_ACCESS_DENIED)
		ok = CreateProcessW(exe, line, NULL, NULL, FALSE, flags, NULL, home, &si, &pi);
	if (!ok) {
		DBG("Wächter: %s", win_error(GetLastError()));
		return;
	}
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
}

static bool session_over;	/* WM_ENDSESSION: the session ends, so does caffeinate */

/* Have every lease we manage renewed at once */
static void leases_due(void)
{
	for (int i = 0; i < K_COUNT; i++)
		if (lease[i].owner)
			lease[i].renew_at = now_ms();
}

static LRESULT CALLBACK session_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg) {
	case WM_ENDSESSION:
		if (!wp)
			break;
		/* Windows may end the process as soon as this returns */
		for (int i = 0; i < K_COUNT; i++)
			lease_end(&lease[i]);
		session_over = true;
		return 0;
	case WM_POWERBROADCAST:
		/* back from sleep: the waits did not count the time asleep, the
		 * renewal may be overdue */
		if (wp == PBT_APMRESUMEAUTOMATIC)
			leases_due();
		return TRUE;
	case WM_TIMECHANGE:
		/* another time zone moves the active hours */
		leases_due();
		return 0;
	}
	return DefWindowProcW(w, msg, wp, lp);
}

/* The hidden window that learns about logoff, shutdown, resume and clock changes (see above) */
static void watch_session_end(void)
{
	WNDCLASSW wc = {
		.lpfnWndProc = session_proc,
		.hInstance = GetModuleHandleW(NULL),
		.lpszClassName = L"caffeinate",
	};

	if (!RegisterClassW(&wc) ||
	    !CreateWindowExW(0, wc.lpszClassName, L"caffeinate", WS_OVERLAPPED, 0, 0, 0, 0,
	                     NULL, NULL, wc.hInstance, NULL))
		DBG("Fenster für das Sitzungsende: %s", win_error(GetLastError()));
}

/* ---------------------------------------------------------------- Asking for administrator rights */

/*
 * -r without administrator rights, started by someone at a console: Windows
 * asks for consent (UAC), then a second, elevated caffeinate holds the lease
 * of -r and nothing else. The other assertions and the command stay in this
 * process, with the rights of the user.
 *
 * The helper watches this process like -w does. It gives the settings back when
 * this process ends, even when that is killed. It has no window of its own and
 * writes its messages to our console.
 */

#define HELPER_ARG      "--update-helper"	/* pid of the caffeinate it works for, -t */

static bool is_helper;		/* this process is the helper */
static HANDLE update_helper;	/* the helper working for this process */

/* The event by which the helper of caffeinate pid says that the lease is taken */
static void ready_name(wchar_t *out, size_t max, DWORD pid)
{
	_snwprintf(out, max, L"Local\\caffeinate-update-helper-%lu", (unsigned long)pid);
	out[max - 1] = L'\0';
}

/*
 * Is there someone to ask? A console on a desktop that is visible; not in
 * scripts with redirected messages, not in a service or over SSH, where
 * nobody would see the question.
 */
static bool can_ask(void)
{
	USEROBJECTFLAGS f;

	return at_terminal() &&
	       GetUserObjectInformationW(GetProcessWindowStation(), UOI_FLAGS, &f, sizeof f, NULL) &&
	       (f.dwFlags & WSF_VISIBLE);
}

/* Start the helper: Windows asks the user. NULL with reason set if there is none. */
static HANDLE helper_start(long timeout)
{
	static wchar_t exe[CMDLINE_MAX];
	wchar_t home[MAX_PATH], args[64];
	SHELLEXECUTEINFOW x = {
		.cbSize = sizeof x,
		.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI,
		.lpVerb = L"runas",
		.lpFile = exe,
		.lpParameters = args,
		.lpDirectory = home,
		.nShow = SW_HIDE,
	};
	DWORD n = GetModuleFileNameW(NULL, exe, CMDLINE_MAX);
	UINT h = GetSystemDirectoryW(home, MAX_PATH);

	if (n == 0 || n >= CMDLINE_MAX || h == 0 || h >= MAX_PATH) {
		fail("Pfad von caffeinate zu lang");
		return NULL;
	}
	_snwprintf(args, sizeof args / sizeof *args, TEXT(HELPER_ARG) L" %lu %ld",
	           (unsigned long)GetCurrentProcessId(), timeout);
	say("-r braucht Administratorrechte, Windows fragt jetzt danach");
	HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
	BOOL ok = ShellExecuteExW(&x);
	DWORD e = GetLastError();
	if (SUCCEEDED(com))
		CoUninitialize();
	if (ok && x.hProcess)
		return x.hProcess;
	if (e == ERROR_CANCELLED)
		fail("Windows Update wird nicht aufgehalten: keine Administratorrechte erteilt");
	else
		fail("Start mit Administratorrechten: %s", win_error(e));
	return NULL;
}

/* Hold the lease of -r through an elevated helper; false with reason set */
static bool ask_admin(long timeout)
{
	SECURITY_ATTRIBUTES sa = { .nLength = sizeof sa };
	wchar_t name[64];

	/* an administrator with an account of its own must be able to set it */
	if (!security_from(L"D:(A;;GA;;;OW)(A;;GA;;;SY)(A;;0x100002;;;BA)", &sa))
		return false;
	ready_name(name, sizeof name / sizeof *name, GetCurrentProcessId());
	HANDLE ready = CreateEventW(&sa, TRUE, FALSE, name);
	DWORD err = GetLastError();
	LocalFree(sa.lpSecurityDescriptor);
	if (!ready) {
		fail("CreateEvent: %s", win_error(err));
		return false;
	}
	update_helper = helper_start(timeout);
	bool ok = update_helper != NULL;
	if (ok) {
		HANDLE h[] = { stop_event, ready, update_helper };
		/* Ctrl+C: the event loop ends at once, and the helper with it */
		if (WaitForMultipleObjects(3, h, FALSE, INFINITE) == WAIT_OBJECT_0 + 2) {
			fail("der Hilfsprozess mit Administratorrechten hat die Sperre nicht angelegt");
			CloseHandle(update_helper);
			update_helper = NULL;
			ok = false;
		}
	}
	CloseHandle(ready);
	return ok;
}

/* The helper ended before us: in order after -t, otherwise its lease is lost */
static void helper_ended(void)
{
	DWORD code;

	if (!GetExitCodeProcess(update_helper, &code) || code != EXIT_SUCCESS)
		say("%s: Sperre verloren: der Hilfsprozess mit Administratorrechten wurde beendet", UPDATE_NAME);
	CloseHandle(update_helper);
	update_helper = NULL;
}

/* In the helper: leave the hidden console it was started with for the one of caffeinate pid */
static void helper_console(DWORD pid)
{
	FreeConsole();
	if (!AttachConsole(pid))
		return;		/* then its messages are lost, nothing else */
	HANDLE c = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
	                       NULL, OPEN_EXISTING, 0, NULL);
	if (c != INVALID_HANDLE_VALUE)
		SetStdHandle(STD_ERROR_HANDLE, c);
}

/* In the helper: the lease is taken, tell caffeinate pid. False if that is not possible. */
static bool helper_ready(DWORD pid)
{
	wchar_t name[64];

	ready_name(name, sizeof name / sizeof *name, pid);
	HANDLE ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, name);
	if (!ready)
		return GetLastError() == ERROR_FILE_NOT_FOUND;	/* nobody is waiting for it */
	SetEvent(ready);
	CloseHandle(ready);
	return true;
}

/* ---------------------------------------------------------------- Acquire and release */

/* Release everything */
static void release_all(void)
{
	for (int i = 0; i < A_COUNT; i++)
		release_one(i);
	for (int i = 0; i < K_COUNT; i++)
		lease_end(&lease[i]);
}

/* The message for a lease that could not be taken */
static void lease_failed(const struct lease *l)
{
	if (*reason && !debug)
		say("%s", reason);
	fprintf(stderr, "Failed to create %s assertion\n", l->kind->name);
}

/* Start a lease for create_assertions(), with its message if that fails */
static bool create_lease(struct lease *l, long timeout)
{
	if (lease_create(l, expiry_after(timeout)))
		return true;
	lease_failed(l);
	return false;
}

/*
 * Like createAssertions() in Apple's source: create the requested assertions in
 * type order, then the leases of -l and -r. false = failure, with the message
 * printed.
 */
static bool create_assertions(const struct options *o)
{
	long timeout = o->timeout;

	for (int i = 0; i < A_COUNT; i++) {
		if (!o->want[i])
			continue;
		if (i == A_USER && timeout == 0)
			timeout = 5;	/* as with Apple, this then applies to all later ones too */
		/* mark it active first so a half-created one is released cleanly */
		as[i].active = true;
		if (!create_one(i)) {
			if (*reason && !debug)
				say("%s", reason);
			fprintf(stderr, "Failed to create %s assertion\n", type_name[i]);
			return false;
		}
		as[i].expires = expiry_after(timeout);
		DBG("%s angelegt%s", type_name[i], as[i].expires == FOREVER ? "" : " (mit Timeout)");
	}
	/* the leases follow -t only, not the implicit 5 s of -u */
	if (o->want[A_LID]) {
		if (!create_lease(&lease[K_LID], o->timeout))
			return false;
		lid_guard_start();
	}
	if (!o->update)
		return true;
	if (!is_helper && !admin_rights() && can_ask()) {
		if (ask_admin(o->timeout))
			return true;
		lease_failed(&lease[K_UPDATE]);
		return false;
	}
	return create_lease(&lease[K_UPDATE], o->timeout);
}

/* ---------------------------------------------------------------- Command */

/*
 * Take one argument off the command line at *p, with the rules of the
 * Windows C runtime: backslashes are literal unless they precede a quote,
 * 2n backslashes and a quote give n backslashes and toggle quoting, 2n+1 give
 * n backslashes and a literal quote, and "" inside quotes is a literal quote.
 * The unquoted value goes to out (if not NULL, cut off at max); *p moves past
 * the argument and the blanks after it.
 */
static void next_arg(const wchar_t **p, wchar_t *out, size_t max)
{
	const wchar_t *s = *p;
	size_t n = 0;
	bool quoted = false;

#define EMIT(c) do { if (out && n + 1 < max) out[n++] = (c); } while (0)
	while (*s && (quoted || (*s != L' ' && *s != L'\t'))) {
		if (*s == L'\\') {
			size_t slashes = 0;
			while (*s == L'\\') {
				slashes++;
				s++;
			}
			for (size_t i = 0; i < (*s == L'"' ? slashes / 2 : slashes); i++)
				EMIT(L'\\');
			if (*s == L'"' && slashes % 2) {
				EMIT(L'"');
				s++;
			}
			continue;
		}
		if (*s == L'"') {
			if (quoted && s[1] == L'"') {
				EMIT(L'"');
				s++;
			} else {
				quoted = !quoted;
			}
			s++;
			continue;
		}
		EMIT(*s);
		s++;
	}
#undef EMIT
	if (out && max)
		out[n] = L'\0';
	while (*s == L' ' || *s == L'\t')
		s++;
	*p = s;
}

/* GetCommandLineW() past the program name, whose quotes group but do not escape */
static const wchar_t *after_program(void)
{
	const wchar_t *p = GetCommandLineW();
	bool quoted = false;

	for (; *p && (quoted || (*p != L' ' && *p != L'\t')); p++)
		if (*p == L'"')
			quoted = !quoted;
	while (*p == L' ' || *p == L'\t')
		p++;
	return p;
}

/*
 * argv for the option parser, split from GetCommandLineW() with next_arg()
 * and in UTF-8. The C runtime's argv comes from the ANSI command line, where
 * best-fit mapping can turn a character into a blank or a quote (U+3000 into
 * ' ' with code page 1252); its argument count could then differ from what
 * command_tail() counts, and the wrong word would start the command.
 */
static char **utf8_argv(int *argc)
{
	static char store[CMDLINE_MAX * 4];	/* at most 3 bytes per UTF-16 unit, plus the NULs */
	static char *args[CMDLINE_MAX / 2 + 2];	/* an argument takes 2 units at least, with its blank */
	static wchar_t one[CMDLINE_MAX];
	static char program[] = NAME;
	const wchar_t *p = after_program();
	size_t used = 0;
	int n = 0;

	args[n++] = program;
	while (*p && n < (int)(sizeof args / sizeof *args) - 1) {
		next_arg(&p, one, CMDLINE_MAX);
		int len = WideCharToMultiByte(CP_UTF8, 0, one, -1, store + used, (int)(sizeof store - used), NULL, NULL);
		if (len <= 0)
			break;	/* cannot happen with these sizes */
		args[n++] = store + used;
		used += (size_t)len;
	}
	args[n] = NULL;
	*argc = n;
	return args;
}

/*
 * The command line from argument number first on, exactly as it was typed:
 * GetCommandLineW() past the program name and the options. Passed on
 * unchanged, it keeps its quoting and characters outside the ANSI code page.
 */
static const wchar_t *command_tail(int first)
{
	const wchar_t *p = after_program();

	for (int i = 1; i < first && *p; i++)
		next_arg(&p, NULL, 0);
	return p;
}

/* Does file exist and is not a directory? */
static bool is_file(const wchar_t *path)
{
	DWORD a = GetFileAttributesW(path);

	return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

/* Is ext (len units, with the dot) one of exts, a list like PATHEXT? */
static bool ext_in(const wchar_t *ext, size_t len, const wchar_t *exts)
{
	for (const wchar_t *e = exts; *e; ) {
		size_t n = wcscspn(e, L";");
		if (n && n == len && !_wcsnicmp(ext, e, len))
			return true;
		e += n + (e[n] == L';');
	}
	return false;
}

/* The file name in path, after the last directory */
static const wchar_t *base_name(const wchar_t *path)
{
	const wchar_t *base = path + wcslen(path);

	while (base > path && !wcschr(L"\\/:", base[-1]))
		base--;
	return base;
}

/* The extension of file name base, with the dot; "" if it has none */
static const wchar_t *extension(const wchar_t *base)
{
	const wchar_t *dot = wcsrchr(base, L'.');

	return dot ? dot : base + wcslen(base);
}

/*
 * Try dir\name (dir may be empty): as it is if complete, otherwise with each
 * extension from exts that CreateProcessW can start. .vbs, .js and the like
 * from PATHEXT need a file association, which it does not follow. Returns
 * true with the hit in path.
 */
static bool try_dir(const wchar_t *dir, size_t dir_len, const wchar_t *name, bool complete,
                    const wchar_t *exts, wchar_t *path, size_t max)
{
	const wchar_t *sep = dir_len && !wcschr(L"\\/", dir[dir_len - 1]) ? L"\\" : L"";

	if (complete) {
		int n = _snwprintf(path, max, L"%.*ls%ls%ls", (int)dir_len, dir, sep, name);
		return n > 0 && (size_t)n < max && is_file(path);
	}
	for (const wchar_t *e = exts; *e; ) {
		size_t len = wcscspn(e, L";");
		if (ext_in(e, len, L".COM;.EXE;.BAT;.CMD")) {
			int n = _snwprintf(path, max, L"%.*ls%ls%ls%.*ls", (int)dir_len, dir, sep, name, (int)len, e);
			if (n > 0 && (size_t)n < max && is_file(path))
				return true;
		}
		e += len + (e[len] == L';');
	}
	return false;
}

/*
 * Find the program the way PowerShell does: a name with a directory only
 * there, any other along PATH alone - not first in the current directory, as
 * cmd.exe and CreateProcessW would, so that an npm.bat planted in a checkout
 * does not run instead of npm.cmd. A name that does not end in one of the
 * extensions from PATHEXT is tried with each of them: "npm" finds npm.cmd,
 * "python3.12" finds python3.12.exe. Returns true with the file in path;
 * false means not found, and nothing else is searched.
 */
static bool find_program(const wchar_t *name, wchar_t *path, size_t max)
{
	static wchar_t dirs[CMDLINE_MAX];
	wchar_t exts[1024];
	const wchar_t *base = base_name(name);

	if (!*base)
		return false;
	DWORD n = GetEnvironmentVariableW(L"PATHEXT", exts, (DWORD)(sizeof exts / sizeof *exts));
	if (n == 0 || n >= sizeof exts / sizeof *exts)
		wcscpy(exts, L".COM;.EXE;.BAT;.CMD");
	const wchar_t *ext = extension(base);
	bool complete = *ext && ext_in(ext, wcslen(ext), exts);
	if (base != name)	/* also as it is: CreateProcessW starts a program whatever its extension */
		return try_dir(L"", 0, name, complete, exts, path, max) ||
		       try_dir(L"", 0, name, true, exts, path, max);

	n = GetEnvironmentVariableW(L"PATH", dirs, CMDLINE_MAX);
	if (n == 0 || n >= CMDLINE_MAX)
		return false;
	for (const wchar_t *d = dirs; *d; ) {
		size_t len = wcscspn(d, L";");
		const wchar_t *dir = d;
		size_t dir_len = len;
		if (dir_len >= 2 && dir[0] == L'"' && dir[dir_len - 1] == L'"') {
			dir++;
			dir_len -= 2;
		}
		if (dir_len && try_dir(dir, dir_len, name, complete, exts, path, max))
			return true;
		d += len + (d[len] == L';');
	}
	return false;
}

/*
 * A batch file runs in cmd.exe. CreateProcessW would start it as
 * "cmd /c <line>", and cmd would look up the first word once more - in the
 * current directory first. So cmd.exe is started here directly, with exactly
 * the file that was found: cmd /d /s /c ""path" rest". /s takes the outer
 * quotes off and leaves the rest alone, /d skips AutoRun commands.
 */
static bool batch_line(wchar_t *path, const wchar_t *rest, wchar_t *app, size_t app_max,
                       wchar_t *line, size_t max)
{
	UINT n = GetSystemDirectoryW(app, (UINT)app_max);

	if (n == 0 || n >= app_max)
		return false;
	int len = _snwprintf(app + n, app_max - n, L"\\cmd.exe");
	if (len <= 0 || (size_t)len >= app_max - n)
		return false;
	for (wchar_t *s = path; *s; s++)	/* ./tool.cmd: cmd takes / for a switch */
		if (*s == L'/')
			*s = L'\\';
	len = _snwprintf(line, max, L"\"%ls\" /d /s /c \"\"%ls\"%ls%ls\"", app, path, *rest ? L" " : L"", rest);
	return len > 0 && (size_t)len < max;
}

static DWORD child_pid;	/* the command's process ID, for ctrl_handler() */

/*
 * Start the command, the rest of the command line from argument first on.
 * Returns its process handle; NULL if it could not be started, with
 * *status set to 127 (not found) or 126, as a shell would.
 */
static HANDLE start_command(int first, int *status)
{
	static wchar_t line[CMDLINE_MAX], program[MAX_PATH * 4], app[MAX_PATH * 4];
	wchar_t name[MAX_PATH * 4];
	const wchar_t *tail = command_tail(first), *rest = tail;
	STARTUPINFOW si = { .cb = sizeof si };
	PROCESS_INFORMATION pi;
	char shown[sizeof details];
	const wchar_t *start = NULL;	/* lpApplicationName */

	next_arg(&rest, name, sizeof name / sizeof *name);
	to_utf8(name, shown, sizeof shown);
	*status = 126;
	if (wcslen(name) >= sizeof name / sizeof *name - 1) {	/* may have been cut off */
		say("Befehlsname zu lang");
		return NULL;
	}
	if (!find_program(name, program, sizeof program / sizeof *program)) {
		say("%s: %s", shown, win_error(ERROR_FILE_NOT_FOUND));
		*status = 127;
		return NULL;
	}

	const wchar_t *ext = extension(base_name(program));
	bool ok;
	if (ext_in(ext, wcslen(ext), L".BAT;.CMD")) {
		if (wcschr(program, L'%')) {	/* cmd would expand %...% in it */
			say("%s: eine Batchdatei mit %% im Pfad lässt sich nicht sicher starten", shown);
			return NULL;
		}
		ok = batch_line(program, rest, app, sizeof app / sizeof *app, line, CMDLINE_MAX);
		start = app;
	} else {
		ok = wcslen(tail) < CMDLINE_MAX;
		if (ok)
			wcscpy(line, tail);	/* CreateProcessW may write to it */
		start = program;
	}
	if (!ok) {
		say("Befehlszeile zu lang");
		return NULL;
	}
	DBG("starte %s%s", shown, start == app ? " mit cmd.exe" : "");
	/* inherit handles: a redirected stdout of caffeinate is the command's
	 * as well. caffeinate's own handles are not inheritable. */
	if (!CreateProcessW(start, line, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
		DWORD e = GetLastError();
		say("%s: %s", shown, win_error(e));
		*status = e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ||
		          e == ERROR_INVALID_NAME ? 127 : 126;
		return NULL;
	}
	CloseHandle(pi.hThread);
	child_pid = pi.dwProcessId;
	snprintf(details, sizeof details, "caffeinate asserting on behalf of '%s' (pid %lu)",
	         shown, (unsigned long)pi.dwProcessId);
	return pi.hProcess;
}

/* Has the process of h ended? Needs only the right to query it. */
static bool has_exited(HANDLE h)
{
	FILETIME created, exited, kernel, user;

	return GetProcessTimes(h, &created, &exited, &kernel, &user) &&
	       (exited.dwLowDateTime | exited.dwHighDateTime) != 0;
}

/*
 * -w on a process we may not even query: does pid still run? Opened anew
 * each time, so a reused pid counts as the same process; nothing better is
 * possible without a handle.
 */
static bool pid_alive(DWORD pid)
{
	HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);

	if (!h)		/* access denied means it exists */
		return GetLastError() != ERROR_INVALID_PARAMETER;
	bool alive = !has_exited(h);
	CloseHandle(h);
	return alive;
}

/* ---------------------------------------------------------------- main */

static bool ignore_ctrl_c;	/* with a command: Ctrl+C and Ctrl+Break are meant for it */

/*
 * Does the command share our console, so that Ctrl+C reaches it? Not if it is
 * a program with windows of its own, notepad for example.
 */
static bool child_on_console(void)
{
	DWORD list[64];
	DWORD n = GetConsoleProcessList(list, 64);

	if (n > 64)
		return true;	/* more than fit: assume it is among them */
	for (DWORD i = 0; i < n; i++)
		if (list[i] == child_pid)
			return true;
	return false;
}

/*
 * Runs on a thread of its own. Ctrl+C, Ctrl+Break and closing the window end
 * caffeinate; with a command, Ctrl+C and Ctrl+Break only if the command does
 * not share the console and would never see them. For a closing window
 * Windows ends the process as soon as this returns, so it waits instead:
 * main() releases everything and exits within the 5 s Windows grants.
 */
static BOOL WINAPI ctrl_handler(DWORD type)
{
	if ((type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT) &&
	    (is_helper || (ignore_ctrl_c && child_on_console())))
		return TRUE;	/* the helper ends with the caffeinate it works for */
	SetEvent(stop_event);
	if (type == CTRL_CLOSE_EVENT || type == CTRL_LOGOFF_EVENT || type == CTRL_SHUTDOWN_EVENT)
		Sleep(INFINITE);
	return TRUE;
}

/*
 * The wait of one loop round: until the earliest deadline, or until the stop
 * event, the watched process, a lease mutex or a window message. Returns
 * the index of the handle that fired, n for a message, -1 for the deadline,
 * -2 on error.
 */
static int wait_any(HANDLE *h, DWORD n, long long next)
{
	long long now = now_ms();
	long long wait = next == FOREVER ? INFINITE : next < now ? 0 : next - now;
	DWORD r = MsgWaitForMultipleObjects(n, h, FALSE, wait >= INFINITE ? INFINITE - 1 : (DWORD)wait,
	                                    QS_ALLINPUT);

	if (r == WAIT_TIMEOUT)
		return -1;
	if (r < WAIT_OBJECT_0 + n + 1)
		return (int)(r - WAIT_OBJECT_0);
	if (r >= WAIT_ABANDONED_0 && r < WAIT_ABANDONED_0 + n)
		return (int)(r - WAIT_ABANDONED_0);	/* a lease mutex, from a killed owner */
	say("MsgWaitForMultipleObjects: %s", win_error(GetLastError()));
	return -2;
}

/* Expire assertions and leases, run the periodic checks; returns the next deadline */
static long long run_timers(long long next)
{
	long long now = now_ms();

	for (int i = 0; i < A_COUNT; i++) {
		if (!as[i].active || as[i].expires == FOREVER)
			continue;
		if (as[i].expires <= now) {
			release_one(i);
			continue;
		}
		next = earlier(next, as[i].expires);
	}
	if (as[A_SYSTEM].active) {
		static bool reported;	/* a failure is reported once, retried every AC_POLL_MS */
		bool ok = update_system_assertion();
		if (!ok && !reported)
			say("%s: %s", type_name[A_SYSTEM], reason);
		reported = !ok;
		next = earlier(next, now + AC_POLL_MS);
	}
	for (int i = 0; i < K_COUNT; i++) {
		struct lease *l = &lease[i];

		if (l->want && l->expires != FOREVER && l->expires <= now)
			lease_end(l);
		if (!l->want)
			continue;
		next = earlier(next, l->expires);
		if (l->owner && l->renew_at <= now)
			lease_tick(l);
		if (l->owner)
			next = earlier(next, l->renew_at);
	}
	return next;
}

/*
 * -w: how to learn of the end of process pid. Usually by waiting on its
 * handle (*proc); if we may not, by querying a handle (*query), which also
 * keeps the pid from being reused; if not even that, by opening it anew each
 * time (*pid_poll). No such process: *deadline = 0, end at once, like Apple.
 * Windows ignores the two low bits of a pid (5 opens process 4), so a pid
 * that is no multiple of 4 is none.
 */
static void watch_pid(DWORD pid, bool invalid, HANDLE *proc, HANDLE *query, DWORD *pid_poll,
                      long long *deadline)
{
	if (invalid) {
		*deadline = 0;
		return;
	}
	*proc = OpenProcess(SYNCHRONIZE, FALSE, pid);
	if (*proc) {
		DBG("warte auf Prozess %lu", (unsigned long)pid);
		return;
	}
	if (GetLastError() == ERROR_INVALID_PARAMETER) {
		*deadline = 0;
		return;
	}
	*query = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
	if (!*query)
		*pid_poll = pid;
	DBG("prüfe jede Sekunde, ob Prozess %lu noch läuft", (unsigned long)pid);
}

/*
 * 1. parse the options the way Apple's getopt loop does
 * 2. with a command: start it; caffeinate waits for it
 * 3. create the assertions
 * 4. event loop, until a timeout, Ctrl+C, a closed window or the end of the
 *    watched process
 * 5. release everything
 */
int main(void)
{
	struct options opt = { .want = { false } };
	const char *env = getenv("CAFFEINATE_DEBUG");
	int argc;
	char **argv = utf8_argv(&argc);

	debug = env && *env && strcmp(env, "0") != 0;
	if (argc == 3 && !strcmp(argv[1], GUARD_ARG))
		return lid_guard((DWORD)strtoul(argv[2], NULL, 10));
	int status = EXIT_SUCCESS;
	if (argc == 4 && !strcmp(argv[1], HELPER_ARG)) {
		is_helper = opt.update = true;
		opt.waitforpid = strtol(argv[2], NULL, 10);
		opt.timeout = strtol(argv[3], NULL, 10);
		opt.cmd = argc;
		helper_console((DWORD)opt.waitforpid);
	} else {
		status = parse_options(argc, argv, &opt);
		if (status >= 0)
			return status;
		lid_recover();
	}

	bool have_cmd = argc - opt.cmd > 0;
	HANDLE proc = NULL;		/* the process whose end is awaited */
	HANDLE query = NULL;		/* -w on a process we may only query: polled */
	DWORD pid_poll = 0;		/* -w on a process we may not even query: polled by pid */
	long long deadline = FOREVER;	/* when caffeinate itself ends (-t without command) */

	stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (!stop_event) {
		say("CreateEvent: %s", win_error(GetLastError()));
		return EXIT_FAILURE;
	}
	ignore_ctrl_c = have_cmd;
	SetConsoleCtrlHandler(ctrl_handler, TRUE);

	if (have_cmd) {
		proc = start_command(opt.cmd, &status);
		if (!proc)
			return status;
	} else {
		deadline = expiry_after(opt.timeout);
		if (opt.waitforpid) {
			if (opt.timeout)
				snprintf(details, sizeof details,
				         "caffeinate asserting on behalf of Process ID %ld for %ld secs",
				         opt.waitforpid, opt.timeout);
			else
				snprintf(details, sizeof details,
				         "caffeinate asserting on behalf of Process ID %ld", opt.waitforpid);
			watch_pid((DWORD)opt.waitforpid, opt.waitforpid < 0 || opt.waitforpid % 4,
			          &proc, &query, &pid_poll, &deadline);
		} else if (opt.timeout) {
			snprintf(details, sizeof details, "caffeinate asserting for %ld secs", opt.timeout);
		} else {
			snprintf(details, sizeof details, "caffeinate asserting forever");
		}
	}

	if (opt.update || opt.want[A_LID])
		watch_session_end();
	if (!create_assertions(&opt)) {
		release_all();
		/* with a command, caffeinate still waits for it, only without locks,
		 * as on Linux, where the command does not notice the failure either */
		if (!have_cmd)
			return EXIT_FAILURE;
	}
	if (is_helper && !helper_ready((DWORD)opt.waitforpid)) {
		release_all();
		return EXIT_FAILURE;
	}
	greet(argc);

	int exit_code = EXIT_SUCCESS;
	bool stopped = false;

	for (;;) {
		long long next = deadline;

		if (deadline != FOREVER && deadline <= now_ms())
			break;
		next = run_timers(next);
		if (query || pid_poll) {
			if (query ? has_exited(query) : !pid_alive(pid_poll))
				break;
			next = earlier(next, now_ms() + PID_POLL_MS);
		}

		/* wait set: stop event, the process if there is one, the helper of -r,
		 * the mutex of each lease while another caffeinate owns it */
		HANDLE h[3 + K_COUNT] = { stop_event };
		DWORD n = 1, i_proc = 0, i_helper = 0, i_mutex[K_COUNT] = { 0 };
		if (proc)
			h[i_proc = n++] = proc;
		if (update_helper)
			h[i_helper = n++] = update_helper;
		for (int i = 0; i < K_COUNT; i++)
			if (lease[i].want && !lease[i].owner)
				h[i_mutex[i] = n++] = lease[i].mutex;

		int r = wait_any(h, n, next);
		if (r == -2) {
			exit_code = EXIT_FAILURE;
			break;
		}
		if (r == 0) {
			stopped = true;
			break;
		}
		if (r > 0 && (DWORD)r == i_proc)
			break;
		if (r > 0 && (DWORD)r == i_helper)
			helper_ended();
		for (int i = 0; i < K_COUNT; i++)
			if (r > 0 && (DWORD)r == i_mutex[i])
				lease_owned(&lease[i]);
		if ((DWORD)r == n) {	/* window messages: only the session end matters */
			MSG m;
			while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE))
				DispatchMessageW(&m);
			if (session_over) {
				stopped = true;	/* the command is still running: no exit code of its own */
				break;
			}
		}
	}

	release_all();
	if (have_cmd && !stopped && exit_code == EXIT_SUCCESS) {
		DWORD code;
		exit_code = GetExitCodeProcess(proc, &code) ? (int)code : EXIT_FAILURE;
	}
	if (proc)
		CloseHandle(proc);
	if (query)
		CloseHandle(query);
	/* everything is released: now end the way Ctrl+C would have ended us */
	if (stopped)
		exit_code = (int)STATUS_CONTROL_C_EXIT;
	return exit_code;
}
