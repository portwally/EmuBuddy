/* EmuBuddy: where the ComputerEyes/2 (ceyes2.c) gets its picture: the
 * computer's camera (SDL3's camera API), or a picture file (setting
 * "ComputerEyes/2 picture", -ceyes2pic) instead.
 *
 * The camera is on only while the IIgs software uses the card (it reads or
 * writes the card's registers), and goes off 10 seconds after the last use.
 * Its newest frame is kept as a small grey picture, cropped to the 4:3 of a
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

extern int	g_ceyes2_slot;
extern char	*g_ceyes2_picture;
extern int	(*g_ceyes2_grab)(unsigned char *grey, int w, int h);
extern int	g_ceyes2_used;

#define CAM_IDLE_MS	10000	/* camera off after this long unused */
#define CAM_WAIT_MS	4000	/* a scan waits this long for a ready camera */
#define CAM_WARM_MS	1000	/* a camera's first frames are dark: wait */

static SDL_Camera	*g_cam = NULL;
static int		g_cam_tried = 0;	/* opening failed or no camera */
static int		g_cam_have = 0;		/* g_cam_grey holds a frame */
static int		g_cam_said = 0;		/* told the user why not */
static unsigned char	g_cam_grey[GW * GH];
static int		g_cam_frames = 0;
static Uint64		g_cam_last_use = 0;
static Uint64		g_cam_first = 0;	/* when its first frame came */

static void	cam_open(void);
static void	cam_take_frames(void);

/* RGBA32 surface -> grey GW x GH, the middle 4:3 of it */
static void
grey_from_surface(SDL_Surface *s, unsigned char *grey)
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
	for(y = 0; y < GH; y++) {
		const unsigned char *row = (const unsigned char *)rgba->pixels +
			(size_t)(cy + (y * ch + ch / 2) / GH) * rgba->pitch;

		for(x = 0; x < GW; x++) {
			const unsigned char *p = row + (size_t)(cx + (x * cw + cw / 2) / GW) * 4;

			grey[y * GW + x] = (unsigned char)((2126 * p[0] + 7152 * p[1] +
							722 * p[2]) / 10000);
		}
	}
	if(rgba != s) {
		SDL_DestroySurface(rgba);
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

/* g_ceyes2_grab: the card takes a picture */
static int
ceyes2_host_grab(unsigned char *grey, int w, int h)
{
	if(w != GW || h != GH) {
		return 0;
	}
	if(g_ceyes2_picture && g_ceyes2_picture[0]) {
		return picture_grab(grey);
	}
	if(!g_cam_have) {
		/* the camera has only just come on: wait until it is ready */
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
		printf("ceyes2: %s\n", g_cam_have ? "camera picture" :
				"no camera picture yet: the grey test ramp");
	}
	if(!g_cam_have) {
		if(!g_cam_said) {
			ui_message("ComputerEyes/2: no camera picture");
			g_cam_said = 1;
		}
		return 0;
	}
	memcpy(grey, g_cam_grey, sizeof(g_cam_grey));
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
			grey_from_surface(last, g_cam_grey);	/* ~ 15 times a second */
			/* ready once the camera has set its exposure */
			g_cam_have = SDL_GetTicks() - g_cam_first >= CAM_WARM_MS;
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

	g_ceyes2_grab = ceyes2_host_grab;
	if(g_ceyes2_used) {
		g_ceyes2_used = 0;
		g_cam_last_use = now;
	}
	used = g_ceyes2_slot && g_cam_last_use && now - g_cam_last_use <= CAM_IDLE_MS;
	if(used != was_used) {
		was_used = used;
		if(getenv("EMUBUDDY_CEYESLOG")) {
			printf("ceyes2: card %s\n", used ? "in use (camera on)" :
							"unused (camera off)");
		}
	}
	if(!g_ceyes2_slot || (g_ceyes2_picture && g_ceyes2_picture[0]) ||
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
