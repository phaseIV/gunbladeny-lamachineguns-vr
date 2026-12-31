// Quest platform: OpenXR session and layers, Touch controllers, AAudio

#include <android/asset_manager.h>
#include <android/log.h>
#include <android_native_app_glue.h>
#include <aaudio/AAudio.h>
#include <dirent.h>
#include <EGL/egl.h>
#include <GLES3/gl32.h>
#define GL_GLEXT_PROTOTYPES
#include <GLES2/gl2ext.h>
#include <jni.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "arcade.h"

#define len(A) (sizeof(A) / sizeof((A)[0]))
#define min(A, B) ((A) < (B) ? (A) : (B))

// The log of the system is overwritten within minutes, so keep a copy in
// Android/data/segamachineguns.vr/files: log.txt, and log-previous.txt of the run before
static FILE *log_file;
#define LOG(...) do { \
	__android_log_print(ANDROID_LOG_INFO, "segaguns", __VA_ARGS__); \
	if (log_file) { \
		fprintf(log_file, __VA_ARGS__); \
		fputc('\n', log_file); \
		fflush(log_file); \
	} \
} while (0)

static void platform_fatal(void);
#define error_if(C, ...) do { \
	if (C) { \
		LOG(__VA_ARGS__); \
		platform_fatal(); \
	} \
} while (0)

// Three pixels for one of the game's
#define UI_W 1488
#define UI_H 1152
#define MSAA 4
#define EYE_SCALE 1.0f         // on top of the recommended eye buffer size
#define REFRESH_RATE 72.0f
#define IMAGES_MAX 8
// The game's text and sights. Far away, so that both eyes agree with the targets behind them
#define PANEL_DIST 12.0f
#define MENU_FADE 0.6        // seconds

#ifndef GL_FRAMEBUFFER_SRGB_EXT
	#define GL_FRAMEBUFFER_SRGB_EXT 0x8DB9
#endif

typedef struct {
	XrSwapchain handle;
	int32_t w, h;
	uint32_t len;
	XrSwapchainImageOpenGLESKHR images[IMAGES_MAX];
} swapchain_t;

static struct android_app *app;
static bool resumed;

static EGLDisplay egl_display;
static EGLConfig egl_config;
static EGLContext egl_context;

static XrInstance instance;
static XrSystemId system_id;
static XrSession session;
static XrSessionState session_state = XR_SESSION_STATE_UNKNOWN;
static bool session_running, session_ended, has_refresh_rate, has_foveation, has_performance;
static XrSpace space, aim_space[2];
static swapchain_t sc_stereo, sc_ui;
static XrViewConfigurationView view_configs[2];

static XrActionSet action_set;
static XrPath hands[2];
static XrAction act_aim, act_trigger, act_grip, act_haptic;
static XrAction act_a, act_b, act_x, act_y, act_menu, act_stick_click;

static char path_userdata[512];
static char rom_file[1024], games_file[1024];


// -----------------------------------------------------------------------------
// Errors and log

static bool xr_ok(XrResult r, const char *what) {
	if (XR_SUCCEEDED(r)) {
		return true;
	}
	char name[XR_MAX_RESULT_STRING_SIZE] = "?";
	if (instance) {
		xrResultToString(instance, r, name);
	}
	LOG("%s failed: %s (%d)", what, name, r);
	return false;
}

#define XR(CALL) error_if(!xr_ok(CALL, #CALL), "OpenXR error")

// The game uses printf(), which goes nowhere on Android
static void *stdout_thread(void *arg) {
	FILE *f = fdopen((int)(intptr_t)arg, "r");
	char line[512];
	while (f && fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\n")] = 0;
		LOG("%s", line);
	}
	return NULL;
}

static void redirect_stdout(void) {
	int fd[2];
	if (pipe(fd) != 0) {
		return;
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	dup2(fd[1], STDOUT_FILENO);
	pthread_t t;
	pthread_create(&t, NULL, stdout_thread, (void *)(intptr_t)fd[0]);
	pthread_detach(t);
}


// -----------------------------------------------------------------------------
// Files and time

// The ROM sets are not in the APK: it is copied into Android/data/segamachineguns.vr/files
static const arcade_game_t *games[8];
static int games_len;
static int chosen = -1;     // the game that runs or loads; -1: the player is choosing
static void find_games(const char *dir) {
	games_len = arcade_games(dir, games, 8);
}

// Supermodel's list of what belongs to each game is in the APK, but is read as a file
static void unpack_games_file(void) {
	snprintf(games_file, sizeof(games_file), "%s/Games.xml", app->activity->internalDataPath);
	AAsset *asset = AAssetManager_open(app->activity->assetManager, "Games.xml", AASSET_MODE_BUFFER);
	FILE *f = asset ? fopen(games_file, "wb") : NULL;
	const size_t size = asset ? AAsset_getLength(asset) : 0;
	const bool good = f && fwrite(AAsset_getBuffer(asset), 1, size, f) == size;
	error_if(!f || fclose(f) != 0 || !good, "Can't write %s", games_file);
	AAsset_close(asset);
}

static double platform_now(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}

// Android restarts the top activity when its process just disappears, so close the activity first.
static void platform_fatal(void) {
	if (app) {
		// Closing waits for this thread to answer the system's messages
		ANativeActivity_finish(app->activity);
		for (int i = 0; i < 200 && !app->destroyRequested; i++) {
			struct android_poll_source *source = NULL;
			if (ALooper_pollOnce(10, NULL, NULL, (void **)&source) >= 0 && source) {
				source->process(app, source);
			}
		}
	}
	_exit(1);
}

static void platform_exit(void) {
	if (session_running) {
		xr_ok(xrRequestExitSession(session), "xrRequestExitSession");
	}
}


// -----------------------------------------------------------------------------
// Audio

static AAudioStream *audio_stream;
static atomic_bool audio_lost;

static aaudio_data_callback_result_t audio_data(AAudioStream *s, void *user, void *data, int32_t frames) {
	arcade_audio(data, frames);
	return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

static void audio_error(AAudioStream *s, void *user, aaudio_result_t error) {
	atomic_store(&audio_lost, true);
}

static void audio_stop(void) {
	if (audio_stream) {
		AAudioStream_requestStop(audio_stream);
		AAudioStream_close(audio_stream);
		audio_stream = NULL;
	}
}

static void audio_start(void) {
	audio_stop();
	atomic_store(&audio_lost, false);
	AAudioStreamBuilder *b;
	if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) {
		return;
	}
	AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
	AAudioStreamBuilder_setChannelCount(b, 2);
	AAudioStreamBuilder_setSampleRate(b, 44100);
	AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_GAME);
	// The callback only copies; arcade.cpp keeps the reserve
	AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
	AAudioStreamBuilder_setDataCallback(b, audio_data, NULL);
	AAudioStreamBuilder_setErrorCallback(b, audio_error, NULL);
	aaudio_result_t r = AAudioStreamBuilder_openStream(b, &audio_stream);
	AAudioStreamBuilder_delete(b);
	if (r != AAUDIO_OK) {
		LOG("audio: %s", AAudio_convertResultToText(r));
		audio_stream = NULL;
		return;
	}
	AAudioStream_requestStart(audio_stream);
	LOG("audio: %d Hz, bursts of %d, buffer %d, mode %d", AAudioStream_getSampleRate(audio_stream), AAudioStream_getFramesPerBurst(audio_stream),
		AAudioStream_getBufferSizeInFrames(audio_stream), AAudioStream_getPerformanceMode(audio_stream));
}


// -----------------------------------------------------------------------------
// EGL

static void egl_init(void) {
	egl_display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	error_if(!eglInitialize(egl_display, NULL, NULL), "eglInitialize: 0x%x", eglGetError());
	const EGLint attribs[] = {
		EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
		EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
		EGL_DEPTH_SIZE, 0, EGL_SAMPLES, 0, EGL_NONE
	};
	EGLint num = 0;
	error_if(!eglChooseConfig(egl_display, attribs, &egl_config, 1, &num) || num < 1, "No EGL config");
	const EGLint ctx_attribs[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE};
	egl_context = eglCreateContext(egl_display, egl_config, EGL_NO_CONTEXT, ctx_attribs);
	error_if(egl_context == EGL_NO_CONTEXT, "eglCreateContext: 0x%x", eglGetError());
	const EGLint pb_attribs[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
	EGLSurface surface = eglCreatePbufferSurface(egl_display, egl_config, pb_attribs);
	error_if(!eglMakeCurrent(egl_display, surface, surface, egl_context), "eglMakeCurrent: 0x%x", eglGetError());
	LOG("GL: %s, %s", glGetString(GL_RENDERER), glGetString(GL_VERSION));
}


// -----------------------------------------------------------------------------
// OpenXR setup

static XrPath to_path(const char *s) {
	XrPath p;
	XR(xrStringToPath(instance, s, &p));
	return p;
}

static void xr_init_instance(void) {
	PFN_xrInitializeLoaderKHR init_loader;
	XR(xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR", (PFN_xrVoidFunction *)&init_loader));
	XrLoaderInitInfoAndroidKHR loader_info = {
		.type = XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR,
		.applicationVM = app->activity->vm,
		.applicationContext = app->activity->clazz
	};
	XR(init_loader((XrLoaderInitInfoBaseHeaderKHR *)&loader_info));

	uint32_t n = 0;
	XR(xrEnumerateInstanceExtensionProperties(NULL, 0, &n, NULL));
	XrExtensionProperties *props = calloc(n, sizeof(*props));
	for (uint32_t i = 0; i < n; i++) {
		props[i].type = XR_TYPE_EXTENSION_PROPERTIES;
	}
	XR(xrEnumerateInstanceExtensionProperties(NULL, n, &n, props));
	const char *extensions[10] = {XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME, XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME};
	uint32_t extensions_len = 2;
	const char *const foveation[] = {XR_FB_SWAPCHAIN_UPDATE_STATE_EXTENSION_NAME, XR_FB_FOVEATION_EXTENSION_NAME, XR_FB_FOVEATION_CONFIGURATION_EXTENSION_NAME};
	int foveation_found = 0;
	for (uint32_t i = 0; i < n; i++) {
		has_refresh_rate |= strcmp(props[i].extensionName, XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME) == 0;
		has_performance |= strcmp(props[i].extensionName, XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME) == 0;
		for (int k = 0; k < len(foveation); k++) {
			foveation_found += strcmp(props[i].extensionName, foveation[k]) == 0;
		}
	}
	free(props);
	has_foveation = foveation_found == len(foveation);
	if (has_refresh_rate) {
		extensions[extensions_len++] = XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME;
	}
	if (has_performance) {
		extensions[extensions_len++] = XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME;
	}
	for (int k = 0; has_foveation && k < len(foveation); k++) {
		extensions[extensions_len++] = foveation[k];
	}

	XrInstanceCreateInfoAndroidKHR android_info = {
		.type = XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR,
		.applicationVM = app->activity->vm,
		.applicationActivity = app->activity->clazz
	};
	XrInstanceCreateInfo info = {
		.type = XR_TYPE_INSTANCE_CREATE_INFO,
		.next = &android_info,
		.applicationInfo = {.applicationName = "sega-guns-vr", .applicationVersion = 1, .apiVersion = XR_API_VERSION_1_0},
		.enabledExtensionCount = extensions_len,
		.enabledExtensionNames = extensions
	};
	XR(xrCreateInstance(&info, &instance));

	XrSystemGetInfo sys_info = {.type = XR_TYPE_SYSTEM_GET_INFO, .formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY};
	XR(xrGetSystem(instance, &sys_info, &system_id));
}

static XrAction create_action(XrActionType type, const char *name, bool both_hands) {
	XrActionCreateInfo info = {
		.type = XR_TYPE_ACTION_CREATE_INFO,
		.actionType = type,
		.countSubactionPaths = both_hands ? 2 : 0,
		.subactionPaths = both_hands ? hands : NULL
	};
	snprintf(info.actionName, sizeof(info.actionName), "%s", name);
	snprintf(info.localizedActionName, sizeof(info.localizedActionName), "%s", name);
	XrAction action;
	XR(xrCreateAction(action_set, &info, &action));
	return action;
}

static void xr_init_actions(void) {
	XrActionSetCreateInfo set_info = {
		.type = XR_TYPE_ACTION_SET_CREATE_INFO, .actionSetName = "game", .localizedActionSetName = "Game"
	};
	XR(xrCreateActionSet(instance, &set_info, &action_set));
	hands[0] = to_path("/user/hand/left");
	hands[1] = to_path("/user/hand/right");

	act_aim = create_action(XR_ACTION_TYPE_POSE_INPUT, "aim", true);
	act_trigger = create_action(XR_ACTION_TYPE_FLOAT_INPUT, "trigger", true);
	act_grip = create_action(XR_ACTION_TYPE_FLOAT_INPUT, "grip", true);
	act_stick_click = create_action(XR_ACTION_TYPE_BOOLEAN_INPUT, "stick_click", true);
	act_haptic = create_action(XR_ACTION_TYPE_VIBRATION_OUTPUT, "haptic", true);
	act_a = create_action(XR_ACTION_TYPE_BOOLEAN_INPUT, "a", false);
	act_b = create_action(XR_ACTION_TYPE_BOOLEAN_INPUT, "b", false);
	act_x = create_action(XR_ACTION_TYPE_BOOLEAN_INPUT, "x", false);
	act_y = create_action(XR_ACTION_TYPE_BOOLEAN_INPUT, "y", false);
	act_menu = create_action(XR_ACTION_TYPE_BOOLEAN_INPUT, "menu", false);

	XrActionSuggestedBinding b[] = {
		{act_aim, to_path("/user/hand/left/input/aim/pose")},
		{act_aim, to_path("/user/hand/right/input/aim/pose")},
		{act_trigger, to_path("/user/hand/left/input/trigger/value")},
		{act_trigger, to_path("/user/hand/right/input/trigger/value")},
		{act_grip, to_path("/user/hand/left/input/squeeze/value")},
		{act_grip, to_path("/user/hand/right/input/squeeze/value")},
		{act_stick_click, to_path("/user/hand/left/input/thumbstick/click")},
		{act_stick_click, to_path("/user/hand/right/input/thumbstick/click")},
		{act_haptic, to_path("/user/hand/left/output/haptic")},
		{act_haptic, to_path("/user/hand/right/output/haptic")},
		{act_a, to_path("/user/hand/right/input/a/click")},
		{act_b, to_path("/user/hand/right/input/b/click")},
		{act_x, to_path("/user/hand/left/input/x/click")},
		{act_y, to_path("/user/hand/left/input/y/click")},
		{act_menu, to_path("/user/hand/left/input/menu/click")},
	};
	XrInteractionProfileSuggestedBinding suggested = {
		.type = XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING,
		.interactionProfile = to_path("/interaction_profiles/oculus/touch_controller"),
		.countSuggestedBindings = len(b),
		.suggestedBindings = b
	};
	XR(xrSuggestInteractionProfileBindings(instance, &suggested));

	XrSessionActionSetsAttachInfo attach = {
		.type = XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO, .countActionSets = 1, .actionSets = &action_set
	};
	XR(xrAttachSessionActionSets(session, &attach));
	for (int i = 0; i < 2; i++) {
		XrActionSpaceCreateInfo aim = {
			.type = XR_TYPE_ACTION_SPACE_CREATE_INFO, .action = act_aim, .subactionPath = hands[i],
			.poseInActionSpace = {.orientation = {0, 0, 0, 1}}
		};
		XR(xrCreateActionSpace(session, &aim, &aim_space[i]));
	}
}

static void swapchain_create(swapchain_t *sc, int64_t format, int32_t w, int32_t h, int layers, bool foveated) {
	XrSwapchainCreateInfoFoveationFB fov = {.type = XR_TYPE_SWAPCHAIN_CREATE_INFO_FOVEATION_FB, .flags = XR_SWAPCHAIN_CREATE_FOVEATION_SCALED_BIN_BIT_FB};
	XrSwapchainCreateInfo info = {
		.type = XR_TYPE_SWAPCHAIN_CREATE_INFO,
		.next = foveated ? &fov : NULL,
		.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT,
		.format = format,
		.sampleCount = 1,
		.width = w, .height = h,
		.faceCount = 1, .arraySize = layers, .mipCount = 1
	};
	XR(xrCreateSwapchain(session, &info, &sc->handle));
	sc->w = w;
	sc->h = h;
	XR(xrEnumerateSwapchainImages(sc->handle, 0, &sc->len, NULL));
	error_if(sc->len > IMAGES_MAX, "Swapchain has %d images", sc->len);
	for (uint32_t i = 0; i < sc->len; i++) {
		sc->images[i].type = XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR;
	}
	XR(xrEnumerateSwapchainImages(sc->handle, sc->len, &sc->len, (XrSwapchainImageBaseHeader *)sc->images));
}

// Fewer pixels at the edges of the lenses
static void set_foveation(void) {
	PFN_xrCreateFoveationProfileFB create;
	PFN_xrUpdateSwapchainFB update;
	if (!has_foveation || XR_FAILED(xrGetInstanceProcAddr(instance, "xrCreateFoveationProfileFB", (PFN_xrVoidFunction *)&create))
		|| XR_FAILED(xrGetInstanceProcAddr(instance, "xrUpdateSwapchainFB", (PFN_xrVoidFunction *)&update))) {
		LOG("no foveation");
		return;
	}
	XrFoveationLevelProfileCreateInfoFB level = {
		.type = XR_TYPE_FOVEATION_LEVEL_PROFILE_CREATE_INFO_FB, .level = XR_FOVEATION_LEVEL_HIGH_FB, .dynamic = XR_FOVEATION_DYNAMIC_LEVEL_ENABLED_FB
	};
	XrFoveationProfileCreateInfoFB info = {.type = XR_TYPE_FOVEATION_PROFILE_CREATE_INFO_FB, .next = &level};
	XrFoveationProfileFB profile;
	if (!xr_ok(create(session, &info, &profile), "xrCreateFoveationProfileFB")) {
		return;
	}
	XrSwapchainStateFoveationFB state = {.type = XR_TYPE_SWAPCHAIN_STATE_FOVEATION_FB, .profile = profile};
	xr_ok(update(sc_stereo.handle, (XrSwapchainStateBaseHeaderFB *)&state), "xrUpdateSwapchainFB");
}

static void xr_init_session(void) {
	PFN_xrGetOpenGLESGraphicsRequirementsKHR get_requirements;
	XR(xrGetInstanceProcAddr(instance, "xrGetOpenGLESGraphicsRequirementsKHR", (PFN_xrVoidFunction *)&get_requirements));
	XrGraphicsRequirementsOpenGLESKHR requirements = {.type = XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
	XR(get_requirements(instance, system_id, &requirements));

	XrGraphicsBindingOpenGLESAndroidKHR binding = {
		.type = XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR,
		.display = egl_display, .config = egl_config, .context = egl_context
	};
	XrSessionCreateInfo info = {.type = XR_TYPE_SESSION_CREATE_INFO, .next = &binding, .systemId = system_id};
	XR(xrCreateSession(instance, &info, &session));

	XrReferenceSpaceCreateInfo space_info = {
		.type = XR_TYPE_REFERENCE_SPACE_CREATE_INFO,
		.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL,
		.poseInReferenceSpace = {.orientation = {0, 0, 0, 1}}
	};
	XR(xrCreateReferenceSpace(session, &space_info, &space));

	uint32_t n = 0;
	view_configs[0].type = view_configs[1].type = XR_TYPE_VIEW_CONFIGURATION_VIEW;
	XR(xrEnumerateViewConfigurationViews(instance, system_id, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &n, view_configs));

	// The game computes in sRGB values. An sRGB swapchain tells the compositor so,
	// while turning off conversion on write keeps blending like on the PSX.
	XR(xrEnumerateSwapchainFormats(session, 0, &n, NULL));
	int64_t *formats = calloc(n, sizeof(int64_t));
	XR(xrEnumerateSwapchainFormats(session, n, &n, formats));
	int64_t format = 0;
	for (uint32_t i = 0; i < n; i++) {
		if (formats[i] == GL_SRGB8_ALPHA8) {
			format = GL_SRGB8_ALPHA8;
		}
	}
	free(formats);
	error_if(!format, "No sRGB swapchain format");
	const char *gl_ext = (const char *)glGetString(GL_EXTENSIONS);
	if (gl_ext && strstr(gl_ext, "GL_EXT_sRGB_write_control")) {
		glDisable(GL_FRAMEBUFFER_SRGB_EXT);
	}
	else {
		LOG("GL_EXT_sRGB_write_control missing, colors will be too bright");
	}

	XrViewConfigurationView *vc = &view_configs[0];
	int w = min((int)(vc->recommendedImageRectWidth * EYE_SCALE), (int)vc->maxImageRectWidth) & ~7;
	int h = min((int)(vc->recommendedImageRectHeight * EYE_SCALE), (int)vc->maxImageRectHeight) & ~7;
	swapchain_create(&sc_stereo, format, w, h, 2, has_foveation);
	set_foveation();
	swapchain_create(&sc_ui, format, UI_W, UI_H, 1, false);
	LOG("eye buffers %dx%d (recommended %dx%d)", w, h, vc->recommendedImageRectWidth, vc->recommendedImageRectHeight);
}

static void request_refresh_rate(void) {
	PFN_xrRequestDisplayRefreshRateFB request;
	if (has_refresh_rate && XR_SUCCEEDED(xrGetInstanceProcAddr(instance, "xrRequestDisplayRefreshRateFB", (PFN_xrVoidFunction *)&request))) {
		xr_ok(request(session, REFRESH_RATE), "xrRequestDisplayRefreshRateFB");
	}
	PFN_xrPerfSettingsSetPerformanceLevelEXT level;
	if (has_performance && XR_SUCCEEDED(xrGetInstanceProcAddr(instance, "xrPerfSettingsSetPerformanceLevelEXT", (PFN_xrVoidFunction *)&level))) {
		xr_ok(level(session, XR_PERF_SETTINGS_DOMAIN_CPU_EXT, XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT), "CPU level");
		xr_ok(level(session, XR_PERF_SETTINGS_DOMAIN_GPU_EXT, XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT), "GPU level");
	}
}


// -----------------------------------------------------------------------------
// Input

static void platform_haptic(int hand, float amplitude, float seconds) {
	if (session_state != XR_SESSION_STATE_FOCUSED) {
		return;
	}
	{
		XrHapticVibration vibration = {
			.type = XR_TYPE_HAPTIC_VIBRATION,
			.duration = seconds * 1e9, .frequency = XR_FREQUENCY_UNSPECIFIED, .amplitude = amplitude
		};
		XrHapticActionInfo info = {.type = XR_TYPE_HAPTIC_ACTION_INFO, .action = act_haptic, .subactionPath = hands[hand]};
		xrApplyHapticFeedback(session, &info, (XrHapticBaseHeader *)&vibration);
	}
}

static float get_float(XrAction action, int hand) {
	XrActionStateGetInfo info = {.type = XR_TYPE_ACTION_STATE_GET_INFO, .action = action, .subactionPath = hands[hand]};
	XrActionStateFloat s = {.type = XR_TYPE_ACTION_STATE_FLOAT};
	return XR_SUCCEEDED(xrGetActionStateFloat(session, &info, &s)) && s.isActive ? s.currentState : 0;
}

static bool get_bool(XrAction action, XrPath hand) {
	XrActionStateGetInfo info = {.type = XR_TYPE_ACTION_STATE_GET_INFO, .action = action, .subactionPath = hand};
	XrActionStateBoolean s = {.type = XR_TYPE_ACTION_STATE_BOOLEAN};
	return XR_SUCCEEDED(xrGetActionStateBoolean(session, &info, &s)) && s.isActive && s.currentState ? 1 : 0;
}

static arcade_view_t view = {.units_per_metre = 1};
static bool centred;
static arcade_gun_t pointers[2];     // in the menu
static float menu_x, menu_y;         // its size, kept while the game loads
static void choose(int game) {
	chosen = game;
	const arcade_game_t *g = games[game];
	LOG("game: %s", g->name);
	view.units_per_metre = g->units_per_metre;
	arcade_screen(&menu_x, &menu_y);
	snprintf(rom_file, sizeof(rom_file), "%s/%s.zip", app->activity->externalDataPath, g->name);
	error_if(!arcade_start(games_file, rom_file, path_userdata, egl_display, egl_config, egl_context), "Can't start the game");
}

static void rotate(const XrQuaternionf *q, const float v[3], float out[3]) {
	float t[3] = {2 * (q->y * v[2] - q->z * v[1]), 2 * (q->z * v[0] - q->x * v[2]), 2 * (q->x * v[1] - q->y * v[0])};
	out[0] = v[0] + q->w * t[0] + q->y * t[2] - q->z * t[1];
	out[1] = v[1] + q->w * t[1] + q->z * t[0] - q->x * t[2];
	out[2] = v[2] + q->w * t[2] + q->x * t[1] - q->y * t[0];
}

// The seat goes where the head is, facing where it looks
static void recentre(const XrPosef *head) {
	const float ahead[3] = {0, 0, -1};
	float d[3];
	rotate(&head->orientation, ahead, d);
	view.yaw = atan2f(-d[0], -d[2]);
	view.seat[0] = head->position.x;
	view.seat[1] = head->position.y;
	view.seat[2] = head->position.z;
	centred = true;
	LOG("seat at %.2f %.2f %.2f, turned %.0f degrees", view.seat[0], view.seat[1], view.seat[2], view.yaw * 57.3f);
}

// Where a hand points on the panel with the game's sights
static bool aim(int hand, XrTime time, float *x, float *y) {
	XrSpaceLocation at = {.type = XR_TYPE_SPACE_LOCATION};
	const XrSpaceLocationFlags valid = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
	if (XR_FAILED(xrLocateSpace(aim_space[hand], space, time, &at)) || (at.locationFlags & valid) != valid) {
		return false;
	}
	const float ahead[3] = {0, 0, -1};
	float d[3], tan_x, tan_y;
	rotate(&at.pose.orientation, ahead, d);
	const float c = cosf(view.yaw), s = sinf(view.yaw);
	const float px = at.pose.position.x - view.seat[0], py = at.pose.position.y - view.seat[1], pz = at.pose.position.z - view.seat[2];
	const float o[3] = {c * px - s * pz, py, s * px + c * pz}, r[3] = {c * d[0] - s * d[2], d[1], s * d[0] + c * d[2]};
	if (r[2] > -0.05f) {
		return false; // points backwards
	}
	const float t = (-PANEL_DIST - o[2]) / r[2];
	arcade_screen(&tan_x, &tan_y);
	*x = fmaxf(-1, fminf(1, (o[0] + r[0] * t) / PANEL_DIST / tan_x));
	*y = fmaxf(-1, fminf(1, (o[1] + r[1] * t) / PANEL_DIST / tan_y));
	return true;
}

static void update_input(XrTime time, const XrPosef *head) {
	XrActiveActionSet active = {.actionSet = action_set};
	XrActionsSyncInfo sync = {.type = XR_TYPE_ACTIONS_SYNC_INFO, .countActiveActionSets = 1, .activeActionSets = &active};
	xrSyncActions(session, &sync); // not focused: all actions become inactive, which releases the buttons

	// The right hand is player 1, the left hand player 2
	arcade_input_t in = {0};
	static double next_kick[2];
	for (int player = 0; player < 2; player++) {
		const int hand = 1 - player;
		arcade_gun_t *g = &in.gun[player];
		g->present = aim(hand, time, &g->x, &g->y);
		g->fire = get_float(act_trigger, hand) > 0.5f;
		if (g->fire && platform_now() > next_kick[player]) {
			next_kick[player] = platform_now() + 0.08;
			platform_haptic(hand, 0.5f, 0.03f);
		}
	}
	in.start[0] = get_bool(act_a, XR_NULL_PATH);
	in.coin[0] = get_bool(act_b, XR_NULL_PATH);
	in.start[1] = get_bool(act_x, XR_NULL_PATH);
	in.coin[1] = get_bool(act_y, XR_NULL_PATH);
	if (chosen < 0) {
		static bool held[2] = {true, true};
		for (int i = 0; i < 2 && chosen < 0; i++) {
			const int at = in.gun[i].present ? menu_at(games_len, in.gun[i].x, in.gun[i].y) : -1;
			if (in.gun[i].fire && !held[i] && at >= 0) {
				choose(at);
			}
			held[i] = in.gun[i].fire;
			pointers[i] = in.gun[i];
		}
	}
	else {
		arcade_input(&in);
	}

	static bool was_down;
	const bool down = get_bool(act_stick_click, hands[0]) || get_bool(act_stick_click, hands[1]) || get_bool(act_menu, XR_NULL_PATH);
	if (head && ((down && !was_down) || !centred)) {
		recentre(head);
	}
	was_down = down;
}


// -----------------------------------------------------------------------------
// Frame loop

static uint32_t swapchain_acquire(swapchain_t *sc) {
	uint32_t index;
	XrSwapchainImageAcquireInfo acquire = {.type = XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
	XR(xrAcquireSwapchainImage(sc->handle, &acquire, &index));
	XrSwapchainImageWaitInfo wait = {.type = XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO, .timeout = XR_INFINITE_DURATION};
	XR(xrWaitSwapchainImage(sc->handle, &wait));
	return sc->images[index].image;
}

static void swapchain_release(swapchain_t *sc) {
	XrSwapchainImageReleaseInfo info = {.type = XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
	XR(xrReleaseSwapchainImage(sc->handle, &info));
}

// The multiview and tile-resolve extensions are looked up at run time
static PFNGLFRAMEBUFFERTEXTUREMULTISAMPLEMULTIVIEWOVRPROC fb_multiview_ms;
static GLuint fbo_stereo, fbo_ui, tex_depth;
static void targets_init(void) {
	fb_multiview_ms = (void *)eglGetProcAddress("glFramebufferTextureMultisampleMultiviewOVR");
	error_if(!fb_multiview_ms, "Missing multiview or multisample GL extension");
	glGenFramebuffers(1, &fbo_stereo);
	glGenFramebuffers(1, &fbo_ui);
	glGenTextures(1, &tex_depth);
	glBindTexture(GL_TEXTURE_2D_ARRAY, tex_depth);
	glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_DEPTH32F_STENCIL8, sc_stereo.w, sc_stereo.h, 2);
	glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
}

static void bind_stereo(uint32_t color) {
	glBindFramebuffer(GL_FRAMEBUFFER, fbo_stereo);
	fb_multiview_ms(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, color, 0, MSAA, 0, 2);
	fb_multiview_ms(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, tex_depth, 0, MSAA, 0, 2);
	static bool checked;
	if (!checked) {
		checked = true;
		GLenum s = glCheckFramebufferStatus(GL_FRAMEBUFFER);
		error_if(s != GL_FRAMEBUFFER_COMPLETE, "eye framebuffer: 0x%x", s);
	}
}

static void bind_ui(uint32_t color) {
	glBindFramebuffer(GL_FRAMEBUFFER, fbo_ui);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
}

static struct { double start, last, draw, worst; int frames, late, drawn; unsigned game; } perf;

static void log_performance(XrDuration period) {
	const double now = platform_now();
	perf.frames++;
	perf.late += perf.last != 0 && (now - perf.last) * 1e9 > period * 1.5;
	perf.last = now;
	if (perf.start != 0 && now - perf.start < 5) {
		return;
	}
	arcade_status_t s;
	arcade_status(&s);
	if (perf.start != 0) {
		const double seconds = now - perf.start;
		LOG("%.1f fps (display %.0f Hz), %d late, drawing %.2f ms CPU (worst %.2f) | game %.1f fps, %.1f ms per frame (worst %.1f), %u late | %u quads, %u batches, scene %.2f ms, %u textures waiting, depth %.0f %.0f %.0f | sound: %u gaps, least reserve %.0f ms, %d late in the system",
			perf.frames / seconds, 1e9 / period, perf.late, perf.draw * 1e3 / (perf.drawn ? perf.drawn : 1), perf.worst * 1e3,
			(s.frames - perf.game) / seconds, s.emulate, s.slowest, s.late, s.quads, s.batches, s.scene, s.waiting, s.depth[0], s.depth[1], s.depth[2],
			s.sound_gaps, s.sound_reserve, audio_stream ? AAudioStream_getXRunCount(audio_stream) : 0);
	}
	const double last = perf.last;
	memset(&perf, 0, sizeof(perf));
	perf.start = now;
	perf.last = last;
	perf.game = s.frames;
}

static void frame(void) {
	XrFrameState fs = {.type = XR_TYPE_FRAME_STATE};
	XrFrameWaitInfo wait_info = {.type = XR_TYPE_FRAME_WAIT_INFO};
	XR(xrWaitFrame(session, &wait_info, &fs));
	XrFrameBeginInfo begin_info = {.type = XR_TYPE_FRAME_BEGIN_INFO};
	XR(xrBeginFrame(session, &begin_info));

	XrCompositionLayerProjectionView proj_views[2];
	XrCompositionLayerProjection proj = {.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION, .space = space, .viewCount = 2, .views = proj_views};
	XrCompositionLayerQuad quad = {.type = XR_TYPE_COMPOSITION_LAYER_QUAD, .space = space};
	const XrCompositionLayerBaseHeader *layers[2];
	uint32_t layers_len = 0;

	XrView views[2] = {{.type = XR_TYPE_VIEW}, {.type = XR_TYPE_VIEW}};
	XrViewState view_state = {.type = XR_TYPE_VIEW_STATE};
	if (fs.shouldRender) {
		XrViewLocateInfo locate = {
			.type = XR_TYPE_VIEW_LOCATE_INFO,
			.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
			.displayTime = fs.predictedDisplayTime, .space = space
		};
		uint32_t n;
		XR(xrLocateViews(session, &locate, &view_state, 2, &n, views));
	}
	const XrViewStateFlags known = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
	const bool located = fs.shouldRender && (view_state.viewStateFlags & known) == known;
	XrPosef head = views[0].pose;
	head.position.x = (views[0].pose.position.x + views[1].pose.position.x) / 2;
	head.position.y = (views[0].pose.position.y + views[1].pose.position.y) / 2;
	head.position.z = (views[0].pose.position.z + views[1].pose.position.z) / 2;
	update_input(fs.predictedDisplayTime, located ? &head : NULL);

	// The menu stays until the game has a picture, and then fades out in its own place
	static double ready_since;
	static bool menu_gone;
	const int ready = located && chosen >= 0 ? arcade_latest() : 0;
	if (ready && !ready_since) {
		ready_since = platform_now();
	}
	const float light = ready_since ? 1 - (platform_now() - ready_since) / MENU_FADE : 1;
	if (light <= 0) {
		menu_gone = true;
	}
	const int latest = menu_gone ? ready : 0;
	const int picture = located && !latest ? 1 : latest;
	if (picture) {
		const double t0 = platform_now();
		uint32_t tex_ui = swapchain_acquire(&sc_ui);
		if (picture == 2) {
			arcade_eye_t eyes[2];
			for (int i = 0; i < 2; i++) {
				const XrPosef *p = &views[i].pose;
				const XrFovf *f = &views[i].fov;
				eyes[i] = (arcade_eye_t){
					.quat = {p->orientation.x, p->orientation.y, p->orientation.z, p->orientation.w},
					.pos = {p->position.x, p->position.y, p->position.z},
					.tan_l = tanf(f->angleLeft), .tan_r = tanf(f->angleRight),
					.tan_u = tanf(f->angleUp), .tan_d = tanf(f->angleDown)
				};
				proj_views[i] = (XrCompositionLayerProjectionView){
					.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW,
					.pose = views[i].pose, .fov = views[i].fov,
					.subImage = {.swapchain = sc_stereo.handle, .imageRect = {.extent = {sc_stereo.w, sc_stereo.h}}, .imageArrayIndex = i}
				};
			}
			bind_stereo(swapchain_acquire(&sc_stereo));
			arcade_draw(eyes, &view, sc_stereo.w, sc_stereo.h);
			GLenum depth = GL_DEPTH_STENCIL_ATTACHMENT;
			glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &depth);
			layers[layers_len++] = (XrCompositionLayerBaseHeader *)&proj;
		}
		bind_ui(tex_ui);
		if (latest) {
			arcade_draw_panel(UI_W, UI_H);
		}
		else {
			static arcade_status_t status;
			static double asked;
			if (chosen >= 0 && platform_now() > asked + 1) {
				asked = platform_now();
				arcade_status(&status);
			}
			const char *folder = strstr(app->activity->externalDataPath, "Android/data");
			menu_draw(games, games_len, chosen, status.failed ? status.error : NULL, folder, pointers, light, UI_W, UI_H);
		}
		glFlush();
		if (picture == 2) {
			swapchain_release(&sc_stereo);
		}
		swapchain_release(&sc_ui);
		static bool checked;
		if (!checked) {
			checked = true;
			LOG("first picture, GL error 0x%x", glGetError());
		}

		float tan_x, tan_y;
		// Gunblade's world comes nearer than PANEL_DIST, and the panel is always in front: it has to be near as well.
		// The guns still aim at PANEL_DIST
		const float panel = latest ? games[chosen]->panel : PANEL_DIST;
		arcade_screen(&tan_x, &tan_y);
		if (chosen >= 0 && !latest) {
			tan_x = menu_x;
			tan_y = menu_y;
		}
		quad.layerFlags = picture == 2 ? XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT : 0;
		quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
		quad.subImage = (XrSwapchainSubImage){.swapchain = sc_ui.handle, .imageRect = {.extent = {UI_W, UI_H}}};
		quad.pose = (XrPosef){
			.orientation = {0, sinf(view.yaw / 2), 0, cosf(view.yaw / 2)},
			.position = {view.seat[0] - sinf(view.yaw) * panel, view.seat[1], view.seat[2] - cosf(view.yaw) * panel}
		};
		quad.size = (XrExtent2Df){2 * tan_x * panel, 2 * tan_y * panel};
		layers[layers_len++] = (XrCompositionLayerBaseHeader *)&quad;

		const double took = platform_now() - t0;
		perf.draw += took;
		perf.worst = fmax(perf.worst, took);
		perf.drawn++;
	}
	log_performance(fs.predictedDisplayPeriod);

	XrFrameEndInfo end_info = {
		.type = XR_TYPE_FRAME_END_INFO,
		.displayTime = fs.predictedDisplayTime,
		.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE,
		.layerCount = layers_len, .layers = layers
	};
	XR(xrEndFrame(session, &end_info));
}

static void poll_xr_events(void) {
	XrEventDataBuffer event = {.type = XR_TYPE_EVENT_DATA_BUFFER};
	while (xrPollEvent(instance, &event) == XR_SUCCESS) {
		if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
			session_ended = true;
		}
		else if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
			session_state = ((XrEventDataSessionStateChanged *)&event)->state;
			LOG("session state %d", session_state);
			switch (session_state) {
				case XR_SESSION_STATE_READY: {
					XrSessionBeginInfo info = {
						.type = XR_TYPE_SESSION_BEGIN_INFO,
						.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO
					};
					XR(xrBeginSession(session, &info));
					session_running = true;
					request_refresh_rate();
					break;
				}
				case XR_SESSION_STATE_FOCUSED:
					arcade_pause(false);
					audio_start();
					break;
				case XR_SESSION_STATE_VISIBLE: // system menu open, or about to stop
				case XR_SESSION_STATE_SYNCHRONIZED:
					arcade_pause(true);
					audio_stop();
					break;
				case XR_SESSION_STATE_STOPPING:
					arcade_pause(true);
					audio_stop();
					session_running = false;
					XR(xrEndSession(session));
					break;
				case XR_SESSION_STATE_EXITING:
				case XR_SESSION_STATE_LOSS_PENDING:
					session_ended = true;
					break;
				default:
					break;
			}
		}
		event = (XrEventDataBuffer){.type = XR_TYPE_EVENT_DATA_BUFFER};
	}
}

static void on_app_cmd(struct android_app *a, int32_t cmd) {
	if (cmd == APP_CMD_RESUME) {
		resumed = true;
	}
	else if (cmd == APP_CMD_PAUSE) {
		resumed = false;
	}
}

void android_main(struct android_app *a) {
	app = a;
	app->onAppCmd = on_app_cmd;
	if (app->activity->externalDataPath) {
		char current[512], previous[512];
		mkdir(app->activity->externalDataPath, 0770);
		snprintf(current, sizeof(current), "%s/log.txt", app->activity->externalDataPath);
		snprintf(previous, sizeof(previous), "%s/log-previous.txt", app->activity->externalDataPath);
		rename(current, previous);
		log_file = fopen(current, "w");
	}
	redirect_stdout();

	JNIEnv *env;
	(*app->activity->vm)->AttachCurrentThread(app->activity->vm, &env, NULL);

	snprintf(path_userdata, sizeof(path_userdata), "%s/", app->activity->internalDataPath);
	mkdir(app->activity->internalDataPath, 0700);
	const char *external = app->activity->externalDataPath;
	error_if(!external, "No folder for the games");
	unpack_games_file();
	find_games(external);
	if (!games_len) {
		LOG("No gunblade.zip or lamachin.zip in %s", external);
	}

	xr_init_instance();
	egl_init();
	xr_init_session();
	xr_init_actions();
	targets_init();
	if (games_len == 1) {
		choose(0);
	}

	while (!app->destroyRequested && !session_ended) {
		struct android_poll_source *source = NULL;
		// Block only while there is nothing to draw
		int timeout = session_running ? 0 : (resumed ? 10 : 250);
		while (ALooper_pollOnce(timeout, NULL, NULL, (void **)&source) >= 0) {
			if (source) {
				source->process(app, source);
			}
			source = NULL;
			timeout = 0;
			if (app->destroyRequested) {
				break;
			}
		}
		poll_xr_events();
		if (session_running) {
			frame();
			if (atomic_load(&audio_lost) && session_state == XR_SESSION_STATE_FOCUSED) {
				audio_start();
			}
		}
	}

	audio_stop();
	if (!app->destroyRequested) {
		ANativeActivity_finish(app->activity);
		// Wait for the activity to go away, or Android starts the app again
		while (!app->destroyRequested) {
			struct android_poll_source *source = NULL;
			if (ALooper_pollOnce(1000, NULL, NULL, (void **)&source) == ALOOPER_POLL_TIMEOUT) {
				break;
			}
			if (source) {
				source->process(app, source);
			}
		}
	}
	// The game keeps its state in globals: make sure the next start is a fresh process
	LOG("exit");
	_exit(0);
}
