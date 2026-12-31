#pragma once
// The arcade machine: runs in its own thread; the headset's thread draws its latest picture
#include <EGL/egl.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct { float quat[4], pos[3], tan_l, tan_r, tan_u, tan_d; } arcade_eye_t;

typedef struct {
	bool present;           // this hand aims a gun
	float x, y;             // on the game's screen, -1 to 1; right and up are positive
	bool fire;
} arcade_gun_t;

typedef struct {
	arcade_gun_t gun[2];
	bool start[2], coin[2];
} arcade_input_t;

typedef struct {
	float units_per_metre;  // size of the game's world
	float seat[3], yaw;     // where the game's camera is in the room
} arcade_view_t;

typedef struct {
	bool running, failed;
	unsigned frames;        // of the game, since the start
	float emulate, slowest; // milliseconds per frame of the game since the last call
	unsigned late;          // frames of the game that weren't ready in time
	unsigned quads, batches, waiting;
	float scene;            // milliseconds to read and pack a scene
	unsigned sound_frames;  // of sound made, since the start
	unsigned sound_gaps;    // times the sound ran out since the last call
	float sound_reserve;    // milliseconds: the least that was left since the last call
	float depth[3];         // 10, 50 and 90% of the distances in the scene, in the game's units
	char error[200];
} arcade_status_t;

typedef struct {
	const char *name, *title;
	float units_per_metre;  // size of the game's world
	float panel;            // metres to the panel with the game's 2D; it looks the same size at any distance
} arcade_game_t;

// The games whose ROM file (<name>.zip) is in the folder
int arcade_games(const char *folder, const arcade_game_t *found[], int most);
// The screen to choose one. menu_at(): the one at a point of the screen, or -1. chosen: -1 while choosing.
// Without games it says what to copy to the folder. message: why the chosen game does not start, or NULL. light: 1, or less while it fades to black
int menu_at(int games, float x, float y);
void menu_draw(const arcade_game_t *const games[], int count, int chosen, const char *message, const char *folder, const arcade_gun_t hands[2], float light, int width, int height);

// Call with the GL context current that will draw. The game shares it.
bool arcade_start(const char *games_xml, const char *rom, const char *save_folder, EGLDisplay display, EGLConfig config, EGLContext context);
void arcade_pause(bool paused);   // also saves the machine's settings and high scores
void arcade_input(const arcade_input_t *input);
void arcade_status(arcade_status_t *status);
void arcade_audio(float *stereo, int frames);   // 44100 Hz

// Drawing. arcade_latest(): 0 nothing yet, 1 only a flat picture, 2 a scene with a transparent panel in front
int arcade_latest(void);
void arcade_draw(const arcade_eye_t eyes[2], const arcade_view_t *view, int width, int height);
void arcade_draw_panel(int width, int height);
void arcade_screen(float *tan_x, float *tan_y);  // half the size of the game's screen as seen from the seat

#ifdef __cplusplus
}
#endif
