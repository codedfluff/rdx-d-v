/* rdx_port.h - between Doom (rdx_game.c, rdx_audio.c: they know its headers)
   and RDX (rdx_main.c: it knows RDX's). Written for RDX; the rest of this
   folder is Doom, see README. */
#pragma once

/* rdx_main.c: */
extern char port_save_dir[];            /* where this game's saves are, with a slash at the end */
unsigned long long port_us(void);       /* microseconds since RDX started */
unsigned char *port_read_file(const char *path, int *size); /* the whole file (unpacked, if it ends in .gz), or NULL */
void port_events(void);                 /* take what the desktop sent: calls game_key and game_mouse */
void port_problem(const char *text);    /* say it in a window, and wait until it has been read */
void port_lock(void);                   /* the sound thread waits meanwhile */
void port_unlock(void);
int port_has_sound(void);

/* rdx_game.c: */
void game_prepare(void);                /* before Doom starts: the controls people expect today */
void game_result(void);  /* prints how a demo came out */
void game_key(int down, int key, int typed);
void game_mouse(int buttons, int dx);
int game_wants_mouse(void);
void game_away(int away);               /* the window lost the keyboard, or has it again */
void game_key_wheel(int by);
void game_quit(void);

/* rdx_audio.c: */
#define PORT_RATE 44100
void audio_mix(short *stereo, int frames);

/* rdx_music.c: */
int music_load(const unsigned char *genmidi, int size);
int music_play(const unsigned char *midi, int size, int loop); /* (copied) 0, or -1: not music */
void music_stop(void);
void music_pause(int on);
void music_volume(int v);               /* 0 to 127 */
int music_playing(void);
void music_mix(float *stereo, int frames); /* adds to what is there; 1.0 is full */

/* The names Doom has for keys that type nothing (doomkeys.h). */
#define DK_RIGHT 0xae
#define DK_LEFT 0xac
#define DK_UP 0xad
#define DK_DOWN 0xaf
#define DK_ESC 27
#define DK_ENTER 13
#define DK_TAB 9
#define DK_BACKSPACE 0x7f
#define DK_PAUSE 0xff
#define DK_SHIFT (0x80 + 0x36)
#define DK_CTRL (0x80 + 0x1d)
#define DK_ALT (0x80 + 0x38)
#define DK_F1 (0x80 + 0x3b) /* to F10 */
#define DK_F11 (0x80 + 0x57)
#define DK_HOME (0x80 + 0x47)
#define DK_END (0x80 + 0x4f)
#define DK_PGUP (0x80 + 0x49)
#define DK_PGDN (0x80 + 0x51)
#define DK_INS (0x80 + 0x52)
#define DK_DEL (0x80 + 0x53)
