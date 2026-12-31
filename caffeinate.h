/*
 * caffeinate.h - what the Linux and the Windows version share
 *
 * Apple's assertion types, the usage line, the guide of --help and the command
 * line parsing. caffeinate.c (Linux) and caffeinate_win.c (Windows) each
 * include it once, after their own system headers; everything in here is
 * static. Each of them defines put_text() and at_terminal().
 */
#ifndef CAFFEINATE_H
#define CAFFEINATE_H

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>	/* getopt(); mingw-w64 has it as well */

#define NAME "caffeinate"

/*
 * An "assertion" (Apple's term) is one request to keep something awake. There
 * is one slot per type, that is per command line flag: -i, -d, -s, -l, -u, -m.
 * -l is not Apple's.
 */
enum { A_IDLE, A_DISPLAY, A_SYSTEM, A_LID, A_USER, A_DISK, A_COUNT };

/*
 * Names as Apple prints them, in the order of Apple's assertionMap; -l has a
 * name of our own. The order matters: assertions are created in it, and the
 * implicit 5 s timeout of -u carries over to those after it (see
 * create_assertions()). A_LID stands before A_USER, so it does not get it.
 */
static const char *const type_name[A_COUNT] = {
	"PreventUserIdleSystemSleep",
	"PreventUserIdleDisplaySleep",
	"PreventSystemSleep",
	"PreventLidSleep",
	"UserIsActive",
	"PreventDiskIdle",
};

/* What the command line asks for */
struct options {
	bool want[A_COUNT];	/* assertion types, indexed by A_* */
	bool update;		/* -r, Windows only: hold off Windows Update restarts */
	long timeout;		/* -t in seconds; 0 = none */
	long waitforpid;	/* -w; 0 = none */
	int cmd;		/* argv index of the command; argc if there is none */
};

/*
 * The texts for the user: Apple's usage line (plus -l, and -r on Windows, which
 * Apple does not have), the guide behind it, and what caffeinate says when it
 * was started without any argument. German, UTF-8.
 */
#ifdef _WIN32
# define USAGE_LINE "usage: caffeinate [-dilrsu] [-t timeout] [-w Process ID] [command arguments...]\n"
# define SLEEP_WORD "Standby"
#else
# define USAGE_LINE "usage: caffeinate [-dilsu] [-t timeout] [-w Process ID] [command arguments...]\n"
# define SLEEP_WORD "Ruhezustand"
#endif

static const char help_text[] =
	USAGE_LINE
	"\n"
	"Hält den Rechner wach: bis Strg+C, oder solange command läuft.\n"
	"Ohne Option gilt -i. Optionen lassen sich zusammenfassen, z. B. -di.\n"
	"\n"
	"Was jede Option sperrt:\n"
	"  -i   " SLEEP_WORD " bei Leerlauf\n"
#ifdef _WIN32
	"  -d   Abschalten des Bildschirms, dazu wie -i\n"
	"  -s   Standby bei Leerlauf, nur am Netzteil\n"
	"  -l   Standby bei Leerlauf und beim Zuklappen; am Netz und im Akkubetrieb\n"
	"  -r   Neustart durch Windows Update; fragt nach Administratorrechten\n"
#else
	"  -d   Abdunkeln, Abschalten und Sperren des Bildschirms, dazu wie -i\n"
	"  -s   jeden Ruhezustand, auch den verlangten; nur am Netzteil\n"
	"  -l   jeden Ruhezustand, auch beim Zuklappen; am Netz und im Akku bis 5 %\n"
#endif
	"  -u   weckt den Bildschirm und wirkt wie -d, ohne -t nur 5 Sekunden\n"
	"  -m   nichts (nur am Mac: Festplatte)\n"
	"\n"
	"Wie lange:\n"
	"  -t Sekunden   die Sperren enden nach dieser Zeit\n"
	"  -w PID        die Sperren enden mit diesem Prozess\n"
	"  command ...   die Sperren gelten, solange command läuft\n"
	"\n"
#ifdef _WIN32
	"Nie gesperrt: Standby von Hand (Menü, Netzschalter), Abmelden,\n"
	"Neustart durch einen Administrator oder ein Installationsprogramm.\n"
#else
	"Nie gesperrt: Herunterfahren, Neustart, Abmelden, Sperren von Hand.\n"
	"Fehlen die Rechte (-l oder -s über SSH), fragt caffeinate nach dem Passwort.\n"
#endif
	"\n"
	"Beispiele:\n"
#ifdef _WIN32
	"  caffeinate -r              kein Standby, kein Neustart durch Windows Update\n"
	"  caffeinate -l              zugeklappt weiterarbeiten, bis Strg+C\n"
	"  caffeinate -dilr           alles auf einmal\n"
#else
	"  caffeinate -il             zugeklappt weiterarbeiten, auch bei Stromausfall\n"
	"  caffeinate -l make         zugeklappt bauen\n"
	"  caffeinate -dil            alles: Bildschirm an, auch zugeklappt wach\n"
#endif
	"  caffeinate -di -t 3600     Rechner und Bildschirm eine Stunde wach\n"
	"  caffeinate -w 4711         wach, bis Prozess 4711 endet\n";

static const char started_text[] =
	"\ncaffeinate läuft jetzt mit -i: kein " SLEEP_WORD " bei Leerlauf, Strg+C beendet.\n";

static void put_text(bool err, const char *utf8);	/* to stderr or stdout */
static bool at_terminal(void);				/* is stderr a terminal? */

static void usage(void)
{
	fputs(USAGE_LINE, stderr);
}

/*
 * Without any argument caffeinate does what Apple's does (-i until it is
 * ended). Someone who typed it at a terminal also gets the guide.
 */
static void greet(int argc)
{
	if (argc != 1 || !at_terminal())
		return;
	put_text(true, help_text);
	put_text(true, started_text);
}

/*
 * strtol(s, NULL, 0) with macOS semantics: there strtol sets errno = EINVAL
 * when it finds no digit; glibc, musl and the Windows CRT do not. Returns
 * false in exactly the cases where Apple's caffeinate calls usage().
 */
static bool mac_strtol(const char *s, long *out)
{
	char *end;

	errno = 0;
	*out = strtol(s, &end, 0);
	if (end == s) {
		/* "0x" without a hex digit: macOS, glibc and musl read the 0 and
		 * stop at the x, the Windows CRT reads nothing */
		const char *p = s;
		while (isspace((unsigned char)*p))
			p++;
		if (*p == '+' || *p == '-')
			p++;
		if (*p == '0')
			return true;
		errno = EINVAL;
	}
	return !(*out == 0 && errno != 0);
}

/*
 * Parse the command line the way Apple's getopt loop does. Returns -1 when
 * caffeinate goes on, otherwise the exit status to end with right away.
 */
static int parse_options(int argc, char **argv, struct options *o)
{
#ifdef _WIN32
	static const char optstring[] = "+:mdhilrsut:w:";
#else
	static const char optstring[] = "+:mdhilsut:w:";
#endif
	int ch;

	/* '+': stop at the first non-option like BSD getopt, which leaves the
	 * command's own flags alone; ':' and opterr = 0: print the messages in BSD
	 * wording instead of glibc's, musl's or mingw's */
	opterr = 0;
	for (;;) {
		/* --help is not Apple's, whose getopt rejects it. optind stands on it
		 * only before the command: a command's own --help stays its own. */
		if (optind < argc && !strcmp(argv[optind], "--help")) {
			put_text(false, help_text);
			return EXIT_SUCCESS;
		}
		ch = getopt(argc, argv, optstring);
		if (ch == -1)
			break;
		switch (ch) {
		case 'm': o->want[A_DISK] = true; break;
		case 'd': o->want[A_DISPLAY] = true; break;
		case 'h': put_text(false, help_text); return EXIT_SUCCESS;
		case 'i': o->want[A_IDLE] = true; break;
		case 'l': o->want[A_LID] = true; break;
		case 'r': o->update = true; break;	/* only in the Windows optstring */
		case 's': o->want[A_SYSTEM] = true; break;
		case 'u': o->want[A_USER] = true; break;
		case 'w':
			if (!mac_strtol(optarg, &o->waitforpid)) {
				usage();
				return EXIT_FAILURE;
			}
			o->waitforpid = (int)o->waitforpid;	/* pid_t in Apple's code */
			break;
		case 't':
			if (!mac_strtol(optarg, &o->timeout)) {
				usage();
				return EXIT_FAILURE;
			}
			if (o->timeout < 0)	/* unsigned in Apple's code: practically infinite */
				o->timeout = LONG_MAX;
			break;
		case ':':
			fprintf(stderr, NAME ": option requires an argument -- %c\n", optopt);
			usage();
			return EXIT_FAILURE;
		default:
			fprintf(stderr, NAME ": illegal option -- %c\n", optopt);
			usage();
			return EXIT_FAILURE;
		}
	}
	o->cmd = optind;

	/* no assertion flag at all: -i is the default. -r is no assertion of
	 * Apple's and does not count. */
	bool any = false;
	for (int i = 0; i < A_COUNT; i++)
		any |= o->want[i];
	if (!any)
		o->want[A_IDLE] = true;
	return -1;
}

#endif
