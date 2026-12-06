/* EmuBuddy: where the ComputerEyes/2 (ceyes2.c) and the Color ComputerEyes
 * GS (ceyesgs.c) get their picture: the computer's camera (SDL3's camera
 * API), or a picture file (setting "ComputerEyes/2 picture", -ceyes2pic)
 * instead.
 *
 * The camera is on only while the IIgs software uses the card (it reads or
 * writes the card's registers), and goes off 10 seconds after the last use.
 * Its newest frame is kept as a small grey (or colour) picture, cropped to the 4:3 of a
 * video picture of the time; the card takes it when the software starts a
 * scan. If the camera has only just come on, the scan waits until it has
 * run for a second, as its first frames are dark (up to 4 seconds). */

#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "ui.h"

#define GW	280
#define GH	193
#define CW	320		/* Color ComputerEyes GS (ceyesgs.c) */
#define CH	200
#define PW	640		/* the preview: 4:3 for the window */
#define PH	480

extern int	g_ceyes2_slot;
extern char	*g_ceyes2_picture;
extern int	(*g_ceyes2_grab)(unsigned char *grey, int w, int h);
extern int	g_ceyes2_used;
extern int	g_ceyesgs_slot;
extern int	(*g_ceyesgs_grab)(unsigned char *rgb, int w, int h);
int		ceyes2_preview(void);	/* the cards' monitor switch is on */
int		ceyesgs_preview(void);

#define CAM_IDLE_MS	10000	/* camera off after this long unused */
#define CAM_WAIT_MS	4000	/* a scan waits this long for a ready camera */
#define CAM_WARM_MS	1000	/* a camera's first frames are dark: wait */

static SDL_Camera	*g_cam = NULL;
static int		g_cam_tried = 0;	/* opening failed or no camera */
static int		g_cam_have = 0;		/* g_cam_grey holds a frame */
static int		g_cam_said = 0;		/* told the user why not */
static unsigned char	g_cam_grey[GW * GH];
static unsigned char	g_cam_rgb[CW * CH * 3];	/* Color ComputerEyes GS */
static unsigned char	g_prev_rgb[PW * PH * 3];
static Uint32		g_prev_pix[PW * PH];	/* the preview, ARGB */
static int		g_prev_new = 0;		/* g_prev_pix changed */
static char		g_prev_file[1024];	/* picture in g_prev_pix */
static int		g_cam_frames = 0;
static Uint64		g_cam_last_use = 0;
static Uint64		g_cam_first = 0;	/* when its first frame came */

static void	cam_open(void);
static void	cam_take_frames(void);

/* Any surface -> w x h RGB (3 bytes a pixel), the middle 4:3 of it */
static void
rgb_from_surface(SDL_Surface *s, unsigned char *rgb, int w, int h)
{
	SDL_Surface	*rgba = s;
	int		cw, ch, cx, cy, x, y;

	if(s->format != SDL_PIXELFORMAT_RGBA32) {
		rgba = SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGBA32);
		if(!rgba) {
			return;
		}
	}
	cw = rgba->w;
	ch = rgba->h;
	if(cw * 3 > ch * 4) {
		cw = ch * 4 / 3;		/* wide: cut the sides */
	} else {
		ch = cw * 3 / 4;		/* tall: cut top and bottom */
	}
	cx = (rgba->w - cw) / 2;
	cy = (rgba->h - ch) / 2;
	for(y = 0; y < h; y++) {
		const unsigned char *row = (const unsigned char *)rgba->pixels +
			(size_t)(cy + (y * ch + ch / 2) / h) * rgba->pitch;

		for(x = 0; x < w; x++) {
			const unsigned char *p = row + (size_t)(cx + (x * cw + cw / 2) / w) * 4;

			memcpy(rgb + (y * w + x) * 3, p, 3);
		}
	}
	if(rgba != s) {
		SDL_DestroySurface(rgba);
	}
}

/* Any surface -> grey GW x GH */
static void
grey_from_surface(SDL_Surface *s, unsigned char *grey)
{
	static unsigned char	rgb[GW * GH * 3];
	int			i;

	rgb_from_surface(s, rgb, GW, GH);
	for(i = 0; i < GW * GH; i++) {
		const unsigned char *p = rgb + i * 3;

		grey[i] = (unsigned char)((2126 * p[0] + 7152 * p[1] + 722 * p[2]) / 10000);
	}
}

static int
picture_grab(unsigned char *grey)
{
	SDL_Surface	*s = SDL_LoadSurface(g_ceyes2_picture);

	if(!s) {
		ui_message("ComputerEyes/2: can't read the picture");
		return 0;
	}
	grey_from_surface(s, grey);
	SDL_DestroySurface(s);
	return 1;
}

/* A card takes a picture from the camera: if the camera has only just come
 * on, wait until it is ready. Returns 1 if there is a frame. */
static int
cam_ready(const char *card)
{
	if(!g_cam_have) {
		Uint64	until = SDL_GetTicks() + CAM_WAIT_MS;

		g_cam_last_use = SDL_GetTicks();
		if(!g_cam && !g_cam_tried) {
			cam_open();
		}
		while(g_cam && !g_cam_have && SDL_GetTicks() < until) {
			SDL_PumpEvents();
			cam_take_frames();
			if(!g_cam_have) {
				SDL_Delay(20);
			}
		}
	}
	if(getenv("EMUBUDDY_CEYESLOG")) {
		printf("%s: %s\n", card, g_cam_have ? "camera picture" :
				"no camera picture yet: the test picture");
	}
	if(!g_cam_have && !g_cam_said) {
		char	msg[80];

		snprintf(msg, sizeof(msg), "%s: no camera picture", card);
		ui_message(msg);
		g_cam_said = 1;
	}
	return g_cam_have;
}

/* g_ceyes2_grab: the ComputerEyes/2 takes a picture */
static int
ceyes2_host_grab(unsigned char *grey, int w, int h)
{
	if(w != GW || h != GH) {
		return 0;
	}
	if(g_ceyes2_picture && g_ceyes2_picture[0]) {
		return picture_grab(grey);
	}
	if(!cam_ready("ComputerEyes/2")) {
		return 0;
	}
	memcpy(grey, g_cam_grey, sizeof(g_cam_grey));
	return 1;
}

/* g_ceyesgs_grab: the Color ComputerEyes GS takes a picture */
static int
ceyesgs_host_grab(unsigned char *rgb, int w, int h)
{
	if(w != CW || h != CH) {
		return 0;
	}
	if(g_ceyes2_picture && g_ceyes2_picture[0]) {
		SDL_Surface	*s = SDL_LoadSurface(g_ceyes2_picture);

		if(!s) {
			ui_message("ComputerEyes: can't read the picture");
			return 0;
		}
		rgb_from_surface(s, rgb, CW, CH);
		SDL_DestroySurface(s);
		return 1;
	}
	if(!cam_ready("Color ComputerEyes")) {
		return 0;
	}
	memcpy(rgb, g_cam_rgb, sizeof(g_cam_rgb));
	return 1;
}

static void
cam_close(void)
{
	if(g_cam) {
		SDL_CloseCamera(g_cam);
		g_cam = NULL;
	}
	g_cam_have = 0;
	g_cam_first = 0;
}

static void
cam_open(void)
{
	SDL_CameraID	*ids;
	int		n = 0;

	g_cam_tried = 1;
	if(!SDL_WasInit(SDL_INIT_CAMERA) && !SDL_InitSubSystem(SDL_INIT_CAMERA)) {
		printf("ComputerEyes/2: no camera support: %s\n", SDL_GetError());
		return;
	}
	ids = SDL_GetCameras(&n);
	if(!ids || n < 1) {
		ui_message("ComputerEyes/2: no camera found");
		SDL_free(ids);
		return;
	}
	g_cam = SDL_OpenCamera(ids[0], NULL);	/* the camera's own format */
	if(!g_cam) {
		printf("ComputerEyes/2: camera: %s\n", SDL_GetError());
	} else {
		printf("ComputerEyes/2: camera %s\n", SDL_GetCameraName(ids[0]));
	}
	SDL_free(ids);
}

/* Keep the camera's newest frame */
static void
cam_take_frames(void)
{
	SDL_Surface	*f, *last = NULL;
	Uint64		ts;

	if(!g_cam || SDL_GetCameraPermissionState(g_cam) !=
					SDL_CAMERA_PERMISSION_STATE_APPROVED) {
		return;
	}
	/* take what came in, keep only the newest */
	while((f = SDL_AcquireCameraFrame(g_cam, &ts)) != NULL) {
		if(last) {
			SDL_ReleaseCameraFrame(g_cam, last);
		}
		last = f;
	}
	if(last) {
		if(!g_cam_first) {
			g_cam_first = SDL_GetTicks();
		}
		if((g_cam_frames++ & 3) == 0 || !g_cam_have) {
			/* ~ 15 times a second, for either card */
			rgb_from_surface(last, g_cam_rgb, CW, CH);
			grey_from_surface(last, g_cam_grey);
			/* ready once the camera has set its exposure */
			g_cam_have = SDL_GetTicks() - g_cam_first >= CAM_WARM_MS;
		}
		if(ceyes2_preview() || ceyesgs_preview()) {
			/* the live picture for the window, every frame */
			int	i;

			rgb_from_surface(last, g_prev_rgb, PW, PH);
			for(i = 0; i < PW * PH; i++) {
				const unsigned char *p = g_prev_rgb + i * 3;

				g_prev_pix[i] = 0xff000000u | (p[0] << 16) | (p[1] << 8) | p[2];
			}
			g_prev_new = 1;
			g_prev_file[0] = 0;
		}
		SDL_ReleaseCameraFrame(g_cam, last);
	}
}

/* Every frame: the camera on while the IIgs uses the card, off 10 seconds
 * after; keep its newest frame. */
void
ceyes2_host_poll(void)
{
	static int	was_used = 0;
	Uint64		now = SDL_GetTicks();
	int		used;

	int		slot = g_ceyes2_slot || g_ceyesgs_slot;

	if(ceyes2_preview() || ceyesgs_preview()) {
		g_ceyes2_used = 1;	/* the camera stays on while it is shown */
	}

	g_ceyes2_grab = ceyes2_host_grab;
	g_ceyesgs_grab = ceyesgs_host_grab;
	if(g_ceyes2_used) {
		g_ceyes2_used = 0;
		g_cam_last_use = now;
	}
	used = slot && g_cam_last_use && now - g_cam_last_use <= CAM_IDLE_MS;
	if(used != was_used) {
		was_used = used;
		if(getenv("EMUBUDDY_CEYESLOG")) {
			printf("ceyes2: card %s\n", used ? "in use (camera on)" :
							"unused (camera off)");
		}
	}
	if(!slot || (g_ceyes2_picture && g_ceyes2_picture[0]) ||
			!g_cam_last_use || now - g_cam_last_use > CAM_IDLE_MS) {
		if(g_cam) {
			cam_close();
		}
		g_cam_tried = 0;
		g_cam_said = 0;
		return;
	}
	if(!g_cam) {
		if(!g_cam_tried) {
			cam_open();
		}
		return;
	}
	cam_take_frames();
}

/* Camera events: the user's answer to the permission question */
void
ceyes2_host_event(const SDL_Event *ev)
{
	if(ev->type == SDL_EVENT_CAMERA_DEVICE_DENIED) {
		ui_message("ComputerEyes/2: the camera is not allowed");
		cam_close();
	} else if(ev->type == SDL_EVENT_CAMERA_DEVICE_APPROVED) {
		ui_message("ComputerEyes/2: camera ready");
	}
}

/* The cards' monitor output: while a program switches it on (EYES's View
 * Video Input, the ComputerEyes/2's monitor relay), the window shows the
 * camera's live picture, or the picture file, as a monitor on the card would
 * (sdl_driver.c draws it like the Second Sight's picture). */
int
ceyes_preview_picture(Uint32 **pix, int *w, int *h, Uint32 *border, int *changed)
{
	if(!ceyes2_preview() && !ceyesgs_preview()) {
		return 0;
	}
	if(g_ceyes2_picture && g_ceyes2_picture[0]) {
		if(strcmp(g_prev_file, g_ceyes2_picture)) {
			SDL_Surface	*s = SDL_LoadSurface(g_ceyes2_picture);
			int		i;

			memset(g_prev_rgb, 0, sizeof(g_prev_rgb));
			if(s) {
				rgb_from_surface(s, g_prev_rgb, PW, PH);
				SDL_DestroySurface(s);
			}
			for(i = 0; i < PW * PH; i++) {
				const unsigned char *p = g_prev_rgb + i * 3;

				g_prev_pix[i] = 0xff000000u | (p[0] << 16) | (p[1] << 8) | p[2];
			}
			snprintf(g_prev_file, sizeof(g_prev_file), "%s", g_ceyes2_picture);
			g_prev_new = 1;
		}
	} else if(g_prev_file[0]) {
		/* back to the camera: black until its next frame */
		memset(g_prev_pix, 0, sizeof(g_prev_pix));
		g_prev_file[0] = 0;
		g_prev_new = 1;
	}
	*pix = g_prev_pix;
	*w = PW;
	*h = PH;
	*border = 0;
	*changed = g_prev_new;
	g_prev_new = 0;
	return 1;
}
