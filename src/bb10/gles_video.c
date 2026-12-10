/*
 *
 * This file is based on Portable ZX-Spectrum emulator.
 * Copyright (C) 2001-2012 SMT, Dexus, Alone Coder, deathsoft, djdron, scor
 *
 * C++ to C code conversion by Pate
 *
 * Modified by DPR for gpsp for Raspberry Pi
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

//#include "GLES/gl.h"
#include "EGL/egl.h"
#include "EGL/eglext.h"
#include "GLES2/gl2.h"
#include <GLES2/gl2ext.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <memory.h>
#include <string.h>
#include "SDL.h"
#include "../logging.h"

static uint32_t frame_width = 0;
static uint32_t frame_height = 0;
static GLint    texFilter = GL_NEAREST;

// Declare in config.c
extern int filterType;

#define	SHOW_ERROR		gles_show_error();

const char *v_shader =
		"attribute vec2 a_position;\n"
		"attribute vec2 a_texcoord;\n"
		"varying vec2 v_texcoord;\n"
		"void main()\n"
		"{\n"
		"    gl_Position = vec4(a_position, 0.0, 1.0);\n"
		"    v_texcoord = a_texcoord;\n"
		"}\n";

const char *fs_basic =
		"uniform lowp sampler2D u_sampler;\n"
		"uniform lowp vec2      u_resolution;\n"
		"varying mediump vec2   v_texcoord;\n"
		"void main()\n"
		"{\n"
		"    gl_FragColor = texture2D(u_sampler, v_texcoord);\n"
		"}\n";

const char *fs_fxaa =
    "uniform lowp sampler2D u_sampler; // Texture0\n"
	"uniform lowp    vec2  u_resolution;\n"
    "varying mediump vec2  v_texcoord;\n"
    "\n"
    "#define FxaaInt2 ivec2\n"
    "#define FxaaFloat2 vec2\n"
    "#define FxaaTexLod0(t, p) texture2D(t, p)\n"
    "#define FxaaTexOff(t, p, o, r) texture2D(t, p + (o * r))\n"
	"#define FXAA_REDUCE_MIN   (1.0/128.0)\n"
	"#define FXAA_REDUCE_MUL   (1.0/16.0)\n"
	"#define FXAA_SPAN_MAX     2.0\n"
    "\n"
	"void main() \n"
	"{ \n"
	"    lowp vec3 c;\n"
	"    lowp float lum;"
	"    mediump vec2 rcpFrame = 1.0/u_resolution;\n"
    "/*---------------------------------------------------------*/\n"
    "/*---------------------------------------------------------*/\n"
    "    lowp vec3 rgbNW = texture2D(u_sampler, v_texcoord + (FxaaFloat2(-1.0,-1.0) * rcpFrame.xy)).xyz;\n"
    "    lowp vec3 rgbNE = texture2D(u_sampler, v_texcoord + (FxaaFloat2( 1.0,-1.0) * rcpFrame.xy)).xyz;\n"
    "    lowp vec3 rgbSW = texture2D(u_sampler, v_texcoord + (FxaaFloat2(-1.0, 1.0) * rcpFrame.xy)).xyz;\n"
    "    lowp vec3 rgbSE = texture2D(u_sampler, v_texcoord + (FxaaFloat2( 1.0, 1.0) * rcpFrame.xy)).xyz;\n"
    "    lowp vec3 rgbM  = texture2D(u_sampler, v_texcoord).xyz;\n"
    "/*---------------------------------------------------------*/\n"
    "    lowp vec3 luma = vec3(0.299, 0.587, 0.114);\n"
    "    lowp float lumaNW = dot(rgbNW, luma);\n"
    "    lowp float lumaNE = dot(rgbNE, luma);\n"
    "    lowp float lumaSW = dot(rgbSW, luma);\n"
    "    lowp float lumaSE = dot(rgbSE, luma);\n"
    "    lowp float lumaM  = dot(rgbM,  luma);\n"
    "/*---------------------------------------------------------*/\n"
    "    lowp float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));\n"
    "    lowp float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));\n"
    "/*---------------------------------------------------------*/\n"
    "    lowp vec2 dir; \n"
    "    dir.x = -((lumaNW + lumaNE) - (lumaSW + lumaSE));\n"
    "    dir.y =  ((lumaNW + lumaSW) - (lumaNE + lumaSE));\n"
    "/*---------------------------------------------------------*/\n"
    "    lowp float dirReduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * (0.25 * FXAA_REDUCE_MUL), FXAA_REDUCE_MIN);\n"
    "    lowp float rcpDirMin = 1.0/(min(abs(dir.x), abs(dir.y)) + dirReduce);\n"
    "    dir = min(FxaaFloat2( FXAA_SPAN_MAX,  FXAA_SPAN_MAX), \n"
    "          max(FxaaFloat2(-FXAA_SPAN_MAX, -FXAA_SPAN_MAX), \n"
    "          dir * rcpDirMin)) * rcpFrame.xy;\n"
    "/*--------------------------------------------------------*/\n"
    "    lowp vec3 rgbA = (1.0/2.0) * (\n"
    "        texture2D(u_sampler, v_texcoord.xy + dir * (1.0/3.0 - 0.5)).xyz +\n"
    "        texture2D(u_sampler, v_texcoord.xy + dir * (2.0/3.0 - 0.5)).xyz);\n"
    "    lowp vec3 rgbB = rgbA * (1.0/2.0) + (1.0/4.0) * (\n"
    "        texture2D(u_sampler, v_texcoord.xy + dir * (0.0/3.0 - 0.5)).xyz +\n"
    "        texture2D(u_sampler, v_texcoord.xy + dir * (3.0/3.0 - 0.5)).xyz);\n"
    "    lowp float lumaB = dot(rgbB, luma);\n"
    "    if((lumaB < lumaMin) || (lumaB > lumaMax))\n"
	"      c = rgbA;\n"
	"    else\n"
    "      c = rgbB;\n"
	"    gl_FragColor = vec4(c,1.0);\n"
	"}\n";

static GLfloat vertices[]  = {-1.0,-1.0, 1.0,-1.0, -1.0,1.0, 1.0,1.0};
static GLfloat texCoords[] = {0.0,1.0, 1.0,1.0, 0.0,0.0, 1.0,0.0};
static GLuint  textures[2];

typedef	struct ShaderInfo {
		GLuint program;
		GLint a_position;
		GLint a_texcoord;
		GLint u_texture;
		GLint u_resolution;
} ShaderInfo;

static ShaderInfo shader;
/* MYA Games: the UI (panel, lists, layers) always uses the plain shader - the FXAA one forces alpha
   to 1, and the rounded game cards need their alpha */
static ShaderInfo ui_shader;

static void shader_lookup(ShaderInfo *s)
{
	glUseProgram(s->program);
	s->a_position   = glGetAttribLocation(s->program, "a_position");
	s->a_texcoord   = glGetAttribLocation(s->program, "a_texcoord");
	s->u_texture    = glGetUniformLocation(s->program, "u_sampler");
	s->u_resolution = glGetUniformLocation(s->program, "u_resolution");
	glUniform1i(s->u_texture, 0);
	if (s->u_resolution >= 0) glUniform2f(s->u_resolution, 480.0f, 360.0f);
}


void gles_show_error()
{
	GLenum error = GL_NO_ERROR;
    error = glGetError();
    if (GL_NO_ERROR != error)
        SLOG("GL Error %x encountered!\n", error);
}

static GLuint CreateShader(GLenum type, const char *shader_src)
{
	GLuint shader = glCreateShader(type);
	if(!shader)
		return 0;

	// Load and compile the shader source
	glShaderSource(shader, 1, &shader_src, NULL);
	glCompileShader(shader);

	// Check the compile status
	GLint compiled = 0;
	glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
	if(!compiled)
	{
		GLint info_len = 0;
		glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &info_len);
		if(info_len > 1)
		{
			char* info_log = (char *)malloc(sizeof(char) * info_len);
			glGetShaderInfoLog(shader, info_len, NULL, info_log);
			// TODO(dspringer): We could really use a logging API.
			SLOG("Error compiling shader:\n%s\n", info_log);
			free(info_log);
		}
		glDeleteShader(shader);
		return 0;
	}
	return shader;
}

static GLuint CreateProgram(const char *vertex_shader_src, const char *fragment_shader_src)
{
	GLuint vertex_shader = CreateShader(GL_VERTEX_SHADER, vertex_shader_src);
	if(!vertex_shader)
		return 0;

	GLuint fragment_shader = CreateShader(GL_FRAGMENT_SHADER, fragment_shader_src);
	if(!fragment_shader)
	{
		glDeleteShader(vertex_shader);
		return 0;
	}

	GLuint program_object = glCreateProgram();
	if(!program_object)
		return 0;
	glAttachShader(program_object, vertex_shader);
	glAttachShader(program_object, fragment_shader);

	// Link the program
	glLinkProgram(program_object);

	// Check the link status
	GLint linked = 0;
	glGetProgramiv(program_object, GL_LINK_STATUS, &linked);
	if(!linked)
	{
		GLint info_len = 0;
		glGetProgramiv(program_object, GL_INFO_LOG_LENGTH, &info_len);
		if(info_len > 1)
		{
			char* info_log = (char *)malloc(info_len);
			glGetProgramInfoLog(program_object, info_len, NULL, info_log);
			// TODO(dspringer): We could really use a logging API.
			SLOG("Error linking program:\n%s\n", info_log);
			free(info_log);
		}
		glDeleteProgram(program_object);
		return 0;
	}
	// Delete these here because they are attached to the program object.
	glDeleteShader(vertex_shader);
	glDeleteShader(fragment_shader);
	return program_object;
}



static void gles2_create()
{
	memset(&shader, 0, sizeof(ShaderInfo));
#ifdef STL100_1
	shader.program = CreateProgram(v_shader, fs_basic);
	texFilter = GL_NEAREST;
#else
	if (filterType == 0) {
	    shader.program = CreateProgram(v_shader, fs_basic);
	    texFilter      = GL_NEAREST;
	} else {
	    shader.program = CreateProgram(v_shader, fs_fxaa);
	    texFilter      = GL_LINEAR;
	}
#endif
	SLOG("gles2: GL_VERSION='%s' renderer='%s' program=%u filter=%d", (const char *)glGetString(GL_VERSION), (const char *)glGetString(GL_RENDERER), shader.program, filterType);
	memset(&ui_shader, 0, sizeof(ShaderInfo));
	ui_shader.program = CreateProgram(v_shader, fs_basic);
	if (ui_shader.program) shader_lookup(&ui_shader);
	if(shader.program)
		shader_lookup(&shader);   /* screen texture is TEXTURE0; the game shader stays current */

	glActiveTexture(GL_TEXTURE0);
	glGenTextures(1, textures);
	glBindTexture(GL_TEXTURE_2D, textures[0]);
	glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, texFilter);
	glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, texFilter);
	glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

	glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_BLEND);
	glDisable(GL_DITHER);
}

static uint32_t screen_width = 0;
static uint32_t screen_height = 0;

static void video_set_filter(uint32_t filter) {
    glBindTexture(GL_TEXTURE_2D, textures[0]);
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, texFilter);
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, texFilter);
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

static void gles2_destroy()
{
	if (ui_shader.program) { glDeleteProgram(ui_shader.program); ui_shader.program = 0; }
	if(!shader.program)
		return;
	glDeleteProgram(shader.program); SHOW_ERROR
}


/* ---- MYA Games 2.4 layout. The game is drawn into a rectangle chosen by the UI (gba10_ui.c):
   - frame mode: inside the in-game frame (title + clock above, buttons below), aspect kept;
   - stretch: the whole screen; zoom: the whole screen, aspect kept, the sides cut off.
   The UI draws its full-screen frame picture first (gba10_frame_under), then the game on top.
   GL viewports are bottom-up; everything here takes top-left screen pixels. */
static int scr_w = 0, scr_h = 0;
static int area[4];                 /* game area for the frame mode (x, y, w, h); w = 0: whole screen */
static int view_mode = 0;           /* 0 frame, 1 stretch, 2 zoom */
static int last_game[4];            /* where the last game frame went */
static GLuint uiTexture = 0;

extern void gba10_frame_under(void);   /* gba10_ui.c */

void video_set_screen(int w, int h)
{
	scr_w = w; scr_h = h;
	SLOG("layout: screen %dx%d", w, h);
}

void video_get_screen(int *w, int *h) { *w = scr_w; *h = scr_h; }
void video_set_game_area(int x, int y, int w, int h) { area[0] = x; area[1] = y; area[2] = w; area[3] = h; }
void video_set_view_mode(int m) { view_mode = m; }

/* the game rectangle for a w x h picture (top-left screen px) */
static void game_rect(int w, int h, int *r)
{
	int ax = 0, ay = 0, aw = scr_w, ah = scr_h;
	float s;
	if (view_mode == 1) { r[0] = 0; r[1] = 0; r[2] = scr_w; r[3] = scr_h; return; }
	if (view_mode == 0 && area[2] > 0 && area[3] > 0) { ax = area[0]; ay = area[1]; aw = area[2]; ah = area[3]; }
	s = (float)aw / w;
	if (view_mode == 2) { if ((float)ah / h > s) s = (float)ah / h; }   /* cover */
	else if ((float)ah / h < s) s = (float)ah / h;                         /* fit */
	r[2] = (int)(w * s + 0.5f); r[3] = (int)(h * s + 0.5f);
	r[0] = ax + (aw - r[2]) / 2; r[1] = ay + (ah - r[3]) / 2;
}

void video_game_rect(int w, int h, int *r) { game_rect(w, h, r); }

static void set_view(const int *r) { glViewport(r[0], scr_h - r[1] - r[3], r[2], r[3]); }

void video_begin_frame(void)
{
	if (scr_w > 0) glViewport(0, 0, scr_w, scr_h);
	glClear(GL_COLOR_BUFFER_BIT);
}

static void draw_quad_s(ShaderInfo *s)
{
	glUseProgram(s->program);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glEnableVertexAttribArray(s->a_position);
	glEnableVertexAttribArray(s->a_texcoord);
	glVertexAttribPointer(s->a_position, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(GLfloat), vertices);
	glVertexAttribPointer(s->a_texcoord, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(GLfloat), texCoords);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}
static void draw_quad(void) { draw_quad_s(&shader); }
static ShaderInfo *ui_prog(void) { return ui_shader.program ? &ui_shader : &shader; }

/* RGB565 UI picture over the whole screen (lists, the in-game frame) */
void video_draw_ui(const uint16_t *pixels, int w, int h, int upload, int fullscreen)
{
	(void)fullscreen;
	if (!shader.program) return;
	if (!uiTexture) {
		glGenTextures(1, &uiTexture);
		glBindTexture(GL_TEXTURE_2D, uiTexture);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		upload = 1;
	}
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, uiTexture);
	{
		/* the frame and the lists share the texture: re-upload whenever the picture changes */
		static int last_w = 0, last_h = 0;
		static const uint16_t *last_px = 0;
		if (upload || w != last_w || h != last_h || pixels != last_px) {
			glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, pixels);
			last_w = w; last_h = h; last_px = pixels;
		}
	}
	glViewport(0, 0, scr_w, scr_h);
	draw_quad_s(ui_prog());
}

#ifdef GBA_USE_RGBA8888
static void gles2_Draw( uint32_t *pixels)
#else
static void gles2_Draw( uint16_t *pixels)
#endif
{
	if(!shader.program)
		return;

	video_begin_frame();
	gba10_frame_under();
	game_rect(240, 160, last_game);
	set_view(last_game);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, textures[0]);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, frame_width, frame_height, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, pixels);
	draw_quad();
	{
		static int logged = 0;
		if (logged < 3) { GLenum e = glGetError(); SLOG("gles2: frame %d %ux%u glError=0x%x game %d,%d %dx%d", logged, frame_width, frame_height, e, last_game[0], last_game[1], last_game[2], last_game[3]); logged++; }
	}
}


void video_init(uint32_t _width, uint32_t _height, uint32_t filter)
{
	if ((_width==0)||(_height==0))
		return;

	frame_width  = _width;
	frame_height = _height;

	screen_height = 720;
	screen_width  = 1280;

	gles2_create();

	video_set_filter(filter);
}


void video_close()
{
	gles2_destroy();
}

#ifdef GBA_USE_RGBA8888
void video_draw(uint32_t *pixels)
#else
void video_draw(uint16_t *pixels)
#endif
{
	gles2_Draw (pixels);

}

/* kept for older callers: there is no separate panel strip any more */
void video_panel_size(int *w, int *h) { *w = scr_w; *h = scr_h; }

/* libretro core frame (RGB565, pitch in pixels) into the game rectangle; the caller has drawn
   the frame under it (video_begin_frame + gba10_frame_under) */
void video_draw_core(const uint16_t *pixels, int w, int h, int pitch_px)
{
	static uint16_t *packed = 0;
	static int packed_n = 0;
	const uint16_t *src = pixels;
	if (!shader.program || !pixels || w <= 0 || h <= 0) return;
	if (pitch_px != w) {   /* GLES2 has no UNPACK_ROW_LENGTH: repack rows */
		int j;
		if (packed_n < w * h) { free(packed); packed = (uint16_t *)malloc((size_t)w * h * 2); packed_n = packed ? w * h : 0; if (!packed) return; }
		for (j = 0; j < h; j++) memcpy(packed + j * w, pixels + j * pitch_px, (size_t)w * 2);
		src = packed;
	}
	game_rect(w, h, last_game);
	set_view(last_game);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, textures[0]);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, src);
	draw_quad();
}

/* ---- MYA Games: GPU layers. A picture is drawn once in software, uploaded here, then moved and
   scaled by the GPU every frame (the Play list cards slide at the display rate this way).
   RGBA layers are blended (rounded game cards over the blurred background). */
#define MAX_LAYERS 14
static GLuint layer_tex[MAX_LAYERS];
static char   layer_alpha[MAX_LAYERS];

static void layer_bind(int id)
{
	glActiveTexture(GL_TEXTURE0);
	if (!layer_tex[id]) {
		glGenTextures(1, &layer_tex[id]);
		glBindTexture(GL_TEXTURE_2D, layer_tex[id]);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	} else glBindTexture(GL_TEXTURE_2D, layer_tex[id]);
}

void video_layer_upload(int id, const uint16_t *pixels, int w, int h)
{
	if (!shader.program || id < 0 || id >= MAX_LAYERS || !pixels || w <= 0 || h <= 0) return;
	layer_bind(id);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, pixels);
	layer_alpha[id] = 0;
}

void video_layer_upload_rgba(int id, const uint8_t *rgba, int w, int h)
{
	if (!shader.program || id < 0 || id >= MAX_LAYERS || !rgba || w <= 0 || h <= 0) return;
	layer_bind(id);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
	layer_alpha[id] = 1;
}

/* x, y, w, h in screen pixels, top-left origin */
void video_layer_draw(int id, int x, int y, int w, int h)
{
	if (!shader.program || id < 0 || id >= MAX_LAYERS || !layer_tex[id] || w <= 0 || h <= 0) return;
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, layer_tex[id]);
	glViewport(x, scr_h - y - h, w, h);
	if (layer_alpha[id]) { glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); }
	draw_quad_s(ui_prog());
	if (layer_alpha[id]) glDisable(GL_BLEND);
}
