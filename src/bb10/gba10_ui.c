/*
 * GBA10 user interface for the BlackBerry Q20 (720x720):
 *  - info panel under the game (game title, save slot, short messages, key hints)
 *  - full-screen game picker (recent games first, keyboard W/S + L/Enter, or tap a row)
 *  - recent games list in misc/gbaemu/recent.txt
 * Everything is drawn into small RGB565 buffers with gpSP's 6x10 font and shown through
 * gles_video.c scaled 3x (pixel-art look, crisp on the square screen).
 *
 * gpSP is GPL; this file is part of the GBA10 build and under the same licence.
 */

#include "../common.h"
#define WANT_FONT_BITS
#include "../font.h"
#include "gles_video.h"
#include "gba10_ui.h"
#include <dirent.h>
#include <string.h>
#include <ctype.h>
#include <sys/stat.h>
#include "../logging.h"

extern u32 savestate_slot;

#define RGB(r, g, b) ((u16)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))

#define C_BG      RGB(0x0E, 0x0B, 0x1C)
#define C_BAR     RGB(0x1E, 0x18, 0x38)
#define C_LINE    RGB(0x6D, 0x4B, 0xC4)
#define C_TEXT    RGB(0xF5, 0xF2, 0xFF)
#define C_SOFT    RGB(0xE6, 0xDF, 0xFF)
#define C_MUTED   RGB(0xA7, 0x9C, 0xC0)
#define C_ACCENT  RGB(0xC0, 0x84, 0xFC)
#define C_CYAN    RGB(0x22, 0xD3, 0xEE)
#define C_SEL     RGB(0x7C, 0x3A, 0xED)

#define PANEL_W 240
#define PANEL_H 80
#define PICK_W  240
#define PICK_H  240

#define SLOT_COUNT 5
#define MAX_ROMS   512
#define MAX_RECENT 5

#define ROMDIR_PHONE "/accounts/1000/shared/misc/roms/gba"
#define ROMDIR_SD    "/accounts/1000/removable/sdcard/misc/roms/gba"
#define RECENT_FILE  "/accounts/1000/shared/misc/gbaemu/recent.txt"

static u16  panel[PANEL_W * PANEL_H];
static int  panel_dirty = 1;
static char game_title[48] = "";
static char panel_msg[48] = "";
static u32  panel_msg_until = 0;

static u16  picker[PICK_W * PICK_H];

/* ------------------------------------------------------------------ drawing helpers */

static void ui_fill(u16 *buf, int bw, int bh, int x, int y, int w, int h, u16 c)
{
  int i, j;
  for (j = y; j < y + h; j++)
  {
    if (j < 0 || j >= bh) continue;
    for (i = x; i < x + w; i++)
      if (i >= 0 && i < bw) buf[j * bw + i] = c;
  }
}

/* transparent-background text; stops at the buffer edge or after maxchars */
static void ui_text(u16 *buf, int bw, int bh, int x, int y, const char *s, u16 fg, int maxchars)
{
  int n = 0;
  while (*s && (maxchars <= 0 || n < maxchars))
  {
    unsigned char ch = (unsigned char)*s++;
    u32 off = _font_offset[ch];
    int r, c;
    if (x + FONT_WIDTH > bw) break;
    for (r = 0; r < FONT_HEIGHT; r++)
    {
      u16 bits = _font_bits[off + r];
      int yy = y + r;
      if (yy < 0 || yy >= bh) continue;
      for (c = 0; c < FONT_WIDTH; c++)
        if ((bits >> (15 - c)) & 1) buf[yy * bw + x + c] = fg;
    }
    x += FONT_WIDTH;
    n++;
  }
}

static int ui_text_width(const char *s) { return (int)strlen(s) * FONT_WIDTH; }

/* ------------------------------------------------------------------ Vietnamese -> ASCII */

static const char *vn_groups[] = {
  "a", "àáảãạăằắẳẵặâầấẩẫậ", "A", "ÀÁẢÃẠĂẰẮẲẴẶÂẦẤẨẪẬ",
  "e", "èéẻẽẹêềếểễệ",       "E", "ÈÉẺẼẸÊỀẾỂỄỆ",
  "i", "ìíỉĩị",             "I", "ÌÍỈĨỊ",
  "o", "òóỏõọôồốổỗộơờớởỡợ", "O", "ÒÓỎÕỌÔỒỐỔỖỘƠỜỚỞỠỢ",
  "u", "ùúủũụưừứửữự",       "U", "ÙÚỦŨỤƯỪỨỬỮỰ",
  "y", "ỳýỷỹỵ",             "Y", "ỲÝỶỸỴ",
  "d", "đ",                 "D", "Đ",
  0
};

/* folds UTF-8 text to plain ASCII for the 6x10 font (Vietnamese letters lose their marks) */
static void fold_ascii(const char *in, char *out, int outsize)
{
  int o = 0;
  while (*in && o < outsize - 1)
  {
    unsigned char ch = (unsigned char)*in;
    if (ch < 0x80)
    {
      out[o++] = (char)ch;
      in++;
      continue;
    }
    {
      int len = (ch >= 0xF0) ? 4 : (ch >= 0xE0) ? 3 : (ch >= 0xC0) ? 2 : 1;
      char seq[5];
      int k, slen, found = 0;
      for (slen = 0; slen < len && in[slen]; slen++) seq[slen] = in[slen];
      seq[slen] = 0;
      for (k = 0; vn_groups[k]; k += 2)
        if (strstr(vn_groups[k + 1], seq)) { out[o++] = vn_groups[k][0]; found = 1; break; }
      if (!found) out[o++] = '?';
      in += slen;
      if (slen < len) break;   /* truncated sequence at the end of the string */
    }
  }
  out[o] = 0;
}

/* "/x/y/Mario & Luigi (VN).gba" -> "Mario & Luigi (VN)" (ASCII) */
static void display_name(const char *path, char *out, int outsize)
{
  char tmp[256];
  const char *base = strrchr(path, '/');
  char *dot;
  base = base ? base + 1 : path;
  strncpy(tmp, base, sizeof(tmp) - 1);
  tmp[sizeof(tmp) - 1] = 0;
  dot = strrchr(tmp, '.');
  if (dot) *dot = 0;
  fold_ascii(tmp, out, outsize);
}

/* ------------------------------------------------------------------ panel */

void gba10_panel_set_game(const char *path)
{
  display_name(path, game_title, sizeof(game_title));
  panel_dirty = 1;
}

void gba10_panel_message(const char *msg)
{
  fold_ascii(msg, panel_msg, sizeof(panel_msg));
  panel_msg_until = SDL_GetTicks() + 2500;
  panel_dirty = 1;
}

void gba10_panel_refresh(void) { panel_dirty = 1; }

static void panel_render(void)
{
  char line[48];
  ui_fill(panel, PANEL_W, PANEL_H, 0, 0, PANEL_W, PANEL_H, C_BG);
  ui_fill(panel, PANEL_W, PANEL_H, 0, 0, PANEL_W, 1, C_LINE);

  ui_text(panel, PANEL_W, PANEL_H, 4, 5, game_title[0] ? game_title : "GBA10", C_TEXT, 39);

  sprintf(line, "O LUU %d/%d", (int)(savestate_slot % SLOT_COUNT) + 1, SLOT_COUNT);
  ui_text(panel, PANEL_W, PANEL_H, 4, 19, line, C_CYAN, 0);
  if (panel_msg[0] && SDL_GetTicks() < panel_msg_until)
    ui_text(panel, PANEL_W, PANEL_H, 4 + ui_text_width(line) + 12, 19, panel_msg, C_ACCENT, 39 - 2 - (int)strlen(line));

  ui_fill(panel, PANEL_W, PANEL_H, 4, 35, PANEL_W - 8, 1, C_BAR);
  ui_text(panel, PANEL_W, PANEL_H, 4, 41, "Z luu nhanh  X tai lai  N doi o luu", C_MUTED, 0);
  ui_text(panel, PANEL_W, PANEL_H, 4, 53, "0 doi game   1-5 chon o luu", C_MUTED, 0);
  ui_text(panel, PANEL_W, PANEL_H, 4, 65, "WASD  L=A K=B  Q/P=L/R  SPACE=START", C_MUTED, 0);
}

void gba10_panel_draw(void)
{
  int upload = 0;
  if (panel_msg[0] && panel_msg_until && SDL_GetTicks() >= panel_msg_until)
  {
    panel_msg[0] = 0;
    panel_msg_until = 0;
    panel_dirty = 1;
  }
  if (panel_dirty)
  {
    panel_render();
    panel_dirty = 0;
    upload = 1;
  }
  video_draw_ui(panel, PANEL_W, PANEL_H, upload, 0);
}

/* ------------------------------------------------------------------ save slots */

void gba10_set_slot(int slot)
{
  char msg[32];
  savestate_slot = (u32)(slot % SLOT_COUNT);
  sprintf(msg, "Da chon o luu %d", (int)savestate_slot + 1);
  gba10_panel_message(msg);
}

void gba10_next_slot(void)
{
  gba10_set_slot((int)(savestate_slot % SLOT_COUNT) + 1);
}

/* ------------------------------------------------------------------ recent games */

static char recent[MAX_RECENT][512];
static int  recent_count = 0;

static void recent_load(void)
{
  FILE *f = fopen(RECENT_FILE, "r");
  recent_count = 0;
  if (!f) return;
  while (recent_count < MAX_RECENT && fgets(recent[recent_count], 512, f))
  {
    char *p = recent[recent_count];
    int l = (int)strlen(p);
    while (l > 0 && (p[l - 1] == '\n' || p[l - 1] == '\r')) p[--l] = 0;
    if (l > 0) recent_count++;
  }
  fclose(f);
}

static void recent_add(const char *path)
{
  int i, j;
  FILE *f;
  recent_load();
  for (i = 0; i < recent_count; i++)
    if (!strcmp(recent[i], path))
    {
      for (j = i; j < recent_count - 1; j++) strcpy(recent[j], recent[j + 1]);
      recent_count--;
      break;
    }
  if (recent_count == MAX_RECENT) recent_count--;
  for (j = recent_count; j > 0; j--) strcpy(recent[j], recent[j - 1]);
  strncpy(recent[0], path, 511);
  recent[0][511] = 0;
  recent_count++;
  mkdir("/accounts/1000/shared/misc/gbaemu", 0777);
  f = fopen(RECENT_FILE, "w");
  if (!f) return;
  for (i = 0; i < recent_count; i++) fprintf(f, "%s\n", recent[i]);
  fclose(f);
}

/* ------------------------------------------------------------------ ROM list */

static char *roms[MAX_ROMS];
static int   rom_count = 0;

static int has_rom_ext(const char *name)
{
  const char *dot = strrchr(name, '.');
  char ext[8];
  int i;
  if (!dot || strlen(dot) > 5) return 0;
  for (i = 0; dot[i] && i < 7; i++) ext[i] = (char)tolower((unsigned char)dot[i]);
  ext[i] = 0;
  if (!strcmp(ext, ".gba") || !strcmp(ext, ".agb") || !strcmp(ext, ".zip")) return 1;
  if (!strcmp(ext, ".bin"))
  {
    char low[32];
    for (i = 0; name[i] && i < 31; i++) low[i] = (char)tolower((unsigned char)name[i]);
    low[i] = 0;
    return strcmp(low, "gba_bios.bin") != 0;
  }
  return 0;
}

static void scan_dir(const char *dir)
{
  DIR *d = opendir(dir);
  struct dirent *e;
  if (!d) return;
  while ((e = readdir(d)) && rom_count < MAX_ROMS)
  {
    char full[512];
    if (e->d_name[0] == '.' || !has_rom_ext(e->d_name)) continue;
    snprintf(full, sizeof(full), "%s/%s", dir, e->d_name);
    roms[rom_count++] = strdup(full);
  }
  closedir(d);
}

static int cmp_name(const void *a, const void *b)
{
  const char *pa = strrchr(*(char * const *)a, '/');
  const char *pb = strrchr(*(char * const *)b, '/');
  return strcasecmp(pa ? pa + 1 : *(char * const *)a, pb ? pb + 1 : *(char * const *)b);
}

static void scan_roms(void)
{
  int i;
  for (i = 0; i < rom_count; i++) free(roms[i]);
  rom_count = 0;
  scan_dir(ROMDIR_PHONE);
  scan_dir(ROMDIR_SD);
  qsort(roms, rom_count, sizeof(char *), cmp_name);
}

int gba10_rom_count(void)
{
  scan_roms();
  return rom_count;
}

/* ------------------------------------------------------------------ picker */

typedef struct
{
  int  header;        /* 1 = section title (not selectable) */
  int  rom;           /* index into roms[] */
  char label[44];
} pick_row;

#define LIST_TOP    22
#define LIST_BOTTOM 222
#define ROW_H       12
#define ROWS_VISIBLE ((LIST_BOTTOM - LIST_TOP) / ROW_H)

static pick_row rows[MAX_ROMS + MAX_RECENT + 2];
static int      row_count = 0;

static void build_rows(void)
{
  int i, j, shown_recent = 0;
  row_count = 0;
  recent_load();
  for (i = 0; i < recent_count && shown_recent < 3; i++)
    for (j = 0; j < rom_count; j++)
      if (!strcmp(recent[i], roms[j]))
      {
        if (shown_recent == 0)
        {
          rows[row_count].header = 1;
          strcpy(rows[row_count].label, "GAN DAY");
          row_count++;
        }
        rows[row_count].header = 0;
        rows[row_count].rom = j;
        display_name(roms[j], rows[row_count].label, sizeof(rows[row_count].label));
        row_count++;
        shown_recent++;
        break;
      }
  rows[row_count].header = 1;
  sprintf(rows[row_count].label, "TAT CA GAME (%d)", rom_count);
  row_count++;
  for (j = 0; j < rom_count; j++)
  {
    rows[row_count].header = 0;
    rows[row_count].rom = j;
    display_name(roms[j], rows[row_count].label, sizeof(rows[row_count].label));
    row_count++;
  }
}

static void picker_render(int sel, int top, int in_game)
{
  int r;
  const char *title = "CHON GAME";
  ui_fill(picker, PICK_W, PICK_H, 0, 0, PICK_W, PICK_H, C_BG);
  ui_fill(picker, PICK_W, PICK_H, 0, 0, PICK_W, 18, C_BAR);
  ui_fill(picker, PICK_W, PICK_H, 0, 18, PICK_W, 1, C_LINE);
  ui_text(picker, PICK_W, PICK_H, 6, 4, "GBA10", C_ACCENT, 0);
  ui_text(picker, PICK_W, PICK_H, PICK_W - 6 - ui_text_width(title), 4, title, C_SOFT, 0);

  for (r = 0; r < ROWS_VISIBLE && top + r < row_count; r++)
  {
    pick_row *row = &rows[top + r];
    int y = LIST_TOP + r * ROW_H;
    if (row->header)
    {
      ui_text(picker, PICK_W, PICK_H, 6, y + 2, row->label, C_CYAN, 0);
      continue;
    }
    if (top + r == sel)
    {
      ui_fill(picker, PICK_W, PICK_H, 2, y, PICK_W - 4, ROW_H, C_SEL);
      ui_text(picker, PICK_W, PICK_H, 6, y + 1, ">", C_TEXT, 0);
    }
    ui_text(picker, PICK_W, PICK_H, 14, y + 1, row->label, top + r == sel ? C_TEXT : C_SOFT, 37);
  }
  /* scroll marks */
  if (top > 0) ui_text(picker, PICK_W, PICK_H, PICK_W - 10, LIST_TOP, "^", C_MUTED, 0);
  if (top + ROWS_VISIBLE < row_count) ui_text(picker, PICK_W, PICK_H, PICK_W - 10, LIST_BOTTOM - 10, "v", C_MUTED, 0);

  ui_fill(picker, PICK_W, PICK_H, 0, 225, PICK_W, 15, C_BAR);
  ui_text(picker, PICK_W, PICK_H, 6, 228,
          in_game ? "W/S chon  L/ENTER choi  K quay lai" : "W/S chon  L/ENTER choi  K thoat", C_MUTED, 0);
}

static int next_item(int from, int dir)
{
  int i = from + dir;
  while (i >= 0 && i < row_count)
  {
    if (!rows[i].header) return i;
    i += dir;
  }
  return from;
}

/* Shows the picker; returns 1 and fills out[] with the chosen ROM path, or 0 when cancelled. */
int gba10_pick_rom(char *out, int in_game)
{
  int sel, top = 0, redraw = 1, result = -1, i;
  u32 last_draw = 0;
  int sw, sh;
  SDL_Event ev;

  out[0] = 0;
  scan_roms();
  if (rom_count == 0) return 0;
  build_rows();
  sel = next_item(-1, 1);
  video_get_screen(&sw, &sh);
  SDL_PauseAudio(1);
  SLOG("picker: %d roms, %d rows", rom_count, row_count);

  while (result < 0)
  {
    while (SDL_PollEvent(&ev))
    {
      if (ev.type == SDL_QUIT) { result = 0; quit(); }
      else if (ev.type == SDL_KEYDOWN)
      {
        SDLKey k = ev.key.keysym.sym;
        if (k == SDLK_w || k == SDLK_UP) sel = next_item(sel, -1);
        else if (k == SDLK_s || k == SDLK_DOWN) sel = next_item(sel, 1);
        else if (k == SDLK_RETURN || k == SDLK_l || k == SDLK_SPACE || k == SDLK_KP_ENTER) result = 1;
        else if (k == SDLK_k || k == SDLK_BACKSPACE || k == SDLK_ESCAPE) result = 0;
        redraw = 1;
      }
      else if (ev.type == SDL_MOUSEBUTTONDOWN && sh > 0)
      {
        /* tap a row: screen pixels -> picker pixels */
        int ly = ev.button.y * PICK_H / sh;
        if (ly >= LIST_TOP && ly < LIST_BOTTOM)
        {
          int r = top + (ly - LIST_TOP) / ROW_H;
          if (r < row_count && !rows[r].header)
          {
            if (r == sel) result = 1;
            sel = r;
            redraw = 1;
          }
        }
      }
    }
    if (sel < top) top = sel;
    if (sel >= top + ROWS_VISIBLE) top = sel - ROWS_VISIBLE + 1;
    if (top > 0 && rows[top - 1].header && sel - (top - 1) < ROWS_VISIBLE) top--;   /* keep the section title visible */

    if (redraw || SDL_GetTicks() - last_draw > 500)
    {
      picker_render(sel, top, in_game);
      video_begin_frame();
      video_draw_ui(picker, PICK_W, PICK_H, 1, 1);
      SDL_GL_SwapBuffers();
      last_draw = SDL_GetTicks();
      redraw = 0;
    }
    else SDL_Delay(16);
  }

  if (result == 1 && sel >= 0 && sel < row_count && !rows[sel].header)
  {
    strncpy(out, roms[rows[sel].rom], 511);
    out[511] = 0;
    recent_add(out);
    gba10_panel_set_game(out);
    SLOG("picker: chose %s", out);
  }
  for (i = 0; i < rom_count; i++) { free(roms[i]); roms[i] = 0; }
  rom_count = 0;
  SDL_PauseAudio(0);
  panel_dirty = 1;
  return out[0] != 0;
}
