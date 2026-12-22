/* Tests for profile.c: reading, writing and the command line. */
#include "../src/profile.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;

#define CHECK(c) do { if(!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while(0)

int
main(void)
{
	Profile	p, q;
	char	buf[4000], err[200], line[2000], *argv[PROFILE_MAX_ARGS];
	const char *path = "/tmp/emubuddy_test_profile.txt";
	int	n;
	FILE	*f = fopen(path, "w");

	fputs("# Games profile\nname = Games\nrom = /roms/ROM03\nramsize = 8M\nmhz = 2.8\n"
		"sl3 = uthernet2  # internet\nsl4 = mockingboard\nsl7 = scsi\n"
		"hard1 = /disks/My System.hdv\nshare = ~/IIgsGames\nscale = 3\ncrt = 1\n"
		"unknown_future_key = keep me\nextra = -g_limit_speed 0 -title 'two words'\n", f);
	fclose(f);
	CHECK(profile_load(&p, path) == 0);
	CHECK(!strcmp(profile_name(&p), "Games"));
	CHECK(!strcmp(profile_get(&p, "SL3"), "uthernet2"));
	CHECK(!strcmp(profile_get(&p, "nothing"), ""));

	n = profile_build_args(&p, "EmuBuddy", "/data/Games", buf, sizeof(buf), argv,
						PROFILE_MAX_ARGS, err, sizeof(err));
	CHECK(n > 0);
	profile_cmdline(argv, n, line, sizeof(line));
	printf("%s\n", line);
	CHECK(strstr(line, "-rom /roms/ROM03"));
	CHECK(strstr(line, "-sl3 uthernet2"));
	CHECK(strstr(line, "-hard1 \"/disks/My System.hdv\""));
	CHECK(strstr(line, "-scale 3"));
	CHECK(strstr(line, "-crt"));
	CHECK(!strstr(line, "-cdrom"));
	{
		Profile	cd = p;			/* the High-Speed SCSI Card with a CD */
		char	line3[2000];

		profile_set(&cd, "sl7", "hsscsi");
		profile_set(&cd, "cdrom", "/disks/My CD.iso");
		profile_set(&cd, "hsscsirom", "/roms/a2hsscsi.zip");
		profile_set(&cd, "fujinet", "on");
		n = profile_build_args(&cd, "EmuBuddy", "/data/Games", buf, sizeof(buf),
					argv, PROFILE_MAX_ARGS, err, sizeof(err));
		CHECK(n > 0);
		profile_cmdline(argv, n, line3, sizeof(line3));
		CHECK(strstr(line3, "-sl7 hsscsi"));
		CHECK(strstr(line3, "-cdrom \"/disks/My CD.iso\""));
		CHECK(strstr(line3, "-hsscsirom /roms/a2hsscsi.zip"));
		CHECK(strstr(line3, "-fujinet on"));
		CHECK(!strstr(line, "-fujinet"));
		CHECK(!strstr(line, "-pcflop1"));
		profile_set(&cd, "sl4", "pctransporter");	/* the PC Transporter with a PC disk */
		profile_set(&cd, "pcflop1", "/disks/DOS boot.img");
		n = profile_build_args(&cd, "EmuBuddy", "/data/Games", buf, sizeof(buf),
					argv, PROFILE_MAX_ARGS, err, sizeof(err));
		CHECK(n > 0);
		profile_cmdline(argv, n, line3, sizeof(line3));
		CHECK(strstr(line3, "-sl4 pctransporter"));
		CHECK(strstr(line3, "-pcflop1 \"/disks/DOS boot.img\""));
		profile_set(&cd, "sl4", "cogs");	/* the CoGS card with a network disk */
		profile_set(&cd, "cogs1", "https://example.com/~me/disk.po");
		n = profile_build_args(&cd, "EmuBuddy", "/data/Games", buf, sizeof(buf),
					argv, PROFILE_MAX_ARGS, err, sizeof(err));
		CHECK(n > 0);
		profile_cmdline(argv, n, line3, sizeof(line3));
		CHECK(strstr(line3, "-sl4 cogs"));
		CHECK(strstr(line3, "-cogs1 https://example.com/~me/disk.po"));
		n = profile_build_args(&p, "EmuBuddy", "/data/Games", buf, sizeof(buf),
					argv, PROFILE_MAX_ARGS, err, sizeof(err));
	}
	CHECK(strstr(line, "-profile Games"));
	CHECK(strstr(line, "-cfg /data/Games/emubuddy.config"));
	CHECK(strstr(line, "-quitshot /data/Games/snap.png"));
	{
		Profile	off = p;			/* no automatic picture for this one */
		char	line2[2000];

		profile_set(&off, "autosnap", "0");
		n = profile_build_args(&off, "EmuBuddy", "/data/Games", buf, sizeof(buf), argv,
						PROFILE_MAX_ARGS, err, sizeof(err));
		profile_cmdline(argv, n, line2, sizeof(line2));
		CHECK(n > 0 && !strstr(line2, "-quitshot"));
		CHECK(!strstr(line2, "-nostatus"));	/* the status bar is shown */
		profile_set(&off, "statusbar", "0");
		n = profile_build_args(&off, "EmuBuddy", "/data/Games", buf, sizeof(buf), argv,
						PROFILE_MAX_ARGS, err, sizeof(err));
		profile_cmdline(argv, n, line2, sizeof(line2));
		CHECK(n > 0 && strstr(line2, "-nostatus"));
	}
	CHECK(strstr(line, "-g_limit_speed 0"));
	CHECK(strstr(line, "-title \"two words\""));
	CHECK(!strstr(line, "-nowindow"));
	CHECK(!strstr(line, "~"));

	/* save and read again: keys, order and the unknown key survive */
	CHECK(profile_save(&p, "/tmp/emubuddy_test_profile2.txt") == 0);
	CHECK(profile_load(&q, "/tmp/emubuddy_test_profile2.txt") == 0);
	CHECK(q.n == p.n);
	CHECK(!strcmp(profile_get(&q, "unknown_future_key"), "keep me"));
	CHECK(!strcmp(q.comments[0], "# Games profile"));

	/* values with " #" or spaces at the ends are written quoted and read
	 * back as they were; a comment after a plain value is still cut */
	profile_set(&q, "flop1", "/disks/Ultima V #1.dsk");
	profile_set(&q, "name", "Game ");
	CHECK(profile_save(&q, "/tmp/emubuddy_test_profile2.txt") == 0);
	CHECK(profile_load(&q, "/tmp/emubuddy_test_profile2.txt") == 0);
	CHECK(!strcmp(profile_get(&q, "flop1"), "/disks/Ultima V #1.dsk"));
	CHECK(!strcmp(profile_get(&q, "name"), "Game "));
	CHECK(!strcmp(profile_get(&q, "unknown_future_key"), "keep me"));

	/* bad slot */
	profile_set(&q, "sl5", "x");
	CHECK(profile_build_args(&q, "EmuBuddy", "", buf, sizeof(buf), argv,
				PROFILE_MAX_ARGS, err, sizeof(err)) == -1);
	CHECK(err[0] != 0);

	remove(path);
	remove("/tmp/emubuddy_test_profile2.txt");
	printf(fails ? "%d FAILED\n" : "all passed\n", fails);
	return fails ? 1 : 0;
}
