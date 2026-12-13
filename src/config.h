#ifndef XTED_CONFIG_H
#define XTED_CONFIG_H

#include <stddef.h>

/* The user's settings file (~/.config/xted/config): "key = value" lines, "#" comments,
 * "[language]" sections that override the language-dependent settings, and a "[keys]"
 * section of "key = command" lines. Parsing never fails: a bad line is skipped and
 * counted, and the first problem is kept as a message with its line number. -1 means
 * "not set" in every field below. */

typedef struct {
    int tab_width;              /* 1..16: how wide a tab character is drawn */
    int expand_tab;             /* Tab inserts spaces */
    int indent_width;           /* 1..16: spaces of one indentation level (0: tab_width) */
    int trim_trailing_space;    /* on save */
    int final_newline;          /* on save: 0 keep as it was, 1 always end with a newline */
    int autosuggest;
    int autopair;               /* typing an opening bracket or quote adds the closing one */
    int suggest_min;            /* letters typed before the popup shows, 1..10 */
    int line_numbers;           /* the numbers of the lines in a margin */
    int invisibles;             /* "show_invisibles": line ends, tabs and trailing spaces shown */
    int wrap;                   /* long lines go on in the rows below instead of scrolling */
    char format[256];           /* "format =": "off", "auto" or a command; "" when not set */
    unsigned set;               /* CFG_*: given by the user, not a default (config_lang) */
} LangCfg;

enum { CFG_TAB_WIDTH = 1, CFG_EXPAND_TAB = 2, CFG_INDENT_WIDTH = 4, CFG_TRIM = 8, CFG_FINAL_NL = 16,
       CFG_AUTOSUGGEST = 32, CFG_AUTOPAIR = 64, CFG_SUGGEST_MIN = 128, CFG_NUMBERS = 256,
       CFG_INVIS = 512, CFG_WRAP = 1024,
       CFG_FORMAT = 2048 };

typedef struct {
    char *name;                 /* language name, lower case */
    LangCfg c;
} LangSection;

typedef struct {
    char *key, *cmd;            /* "ctrl+s" = "save" */
    int line;
} KeyLine;

typedef struct {
    char *name, *cmd;           /* [ai] "sonnet = claude -p --model sonnet", [run] "tests = make" */
} NamedCmd;

/* The commands kept for Alt+R and Alt+K: [run] and [filters], "name = command". */
enum { CMDS_RUN, CMDS_FILTER, CMDS_KINDS };

typedef struct {
    LangCfg base;               /* settings outside any section, over the defaults */
    char theme[64];             /* "" when not set */
    char language[16];          /* "auto", a language code, "" when not set */
    char terminal[256];         /* "terminal =": the emulator of xted --desktop, "" when not set */
    char ai[512];               /* "ai =": a model of [ai] or the command itself, "" for none */
    int ai_context;             /* "ai_context =": lines of the file sent at most, -1 not set */
    int ai_side;                /* "ai_chat =": 1 the chat beside the text, 0 below, -1 not set */
    int clipboard;              /* copies also go to the system clipboard (OSC 52) */
    int git;                    /* Git indicators in the margin */
    int mouse;                  /* the terminal reports clicks and the wheel */
    int single_instance;        /* the first xted gets the files of xted --remote; -1 not set (on) */
    int keep_unsaved;           /* the buffers with no file kept between sessions; -1 not set (on) */
    int recover;                /* copies of the changed files, for after a crash; -1 (on) */
    int update_check;           /* look for a new version at start, once a day; -1 (on) */
    int recent_files;           /* the list of the files opened last (Alt+P); -1 not set (on) */
    int current_function;       /* the definition the cursor is in, on the status bar; -1 (on) */
    int menubar;                /* the menu bar on the top row; -1 (on) */
    int colors;                 /* COLOR_* forced by "colors =", -1 for auto (from the terminal) */
    int glyphs;                 /* "glyphs =": 0 unicode, 1 windows, 2 ascii, -1 when not set */
    int keybar;                 /* "keybar =": 0 message, 1 line, 2 off, -1 when not set */
    int images;                 /* "images =": GFX_* of gfx.h, -1 when not set */
    LangSection *lang;
    size_t nlang, langcap;
    KeyLine *keys;
    size_t nkeys, keycap;
    NamedCmd *ai_models;        /* the [ai] section, in the order of the file */
    size_t nai;
    NamedCmd *cmds[CMDS_KINDS]; /* [run] and [filters], in the order of the file */
    size_t ncmds[CMDS_KINDS];
    int nerrors;
    char first_error[160];      /* "riga 3: ..." */
} Config;

void config_init(Config *c);
void config_free(Config *c);
/* The AI command in use: the model that "ai =" names, else the value of "ai =" itself, else
 * the first model of [ai]; "" for none. */
const char *config_ai_cmd(const Config *c);
/* The index in ai_models of the model in use, -1 when "ai =" is a command (or nothing). */
long config_ai_model(const Config *c);
/* Sets (cmd not NULL) or removes the model called name. */
void config_ai_set(Config *c, const char *name, const char *cmd);

/* Sets (cmd not NULL) or removes the command called name of [run] or [filters]. */
void config_cmd_set(Config *c, int kind, const char *name, const char *cmd);
/* The index of the command called name, -1 if none. */
long config_cmd_find(const Config *c, int kind, const char *name);
/* The section of a kind: "run", "filters". */
const char *config_cmd_section(int kind);

/* Parses text; returns the number of bad lines (also in c->nerrors). */
int config_parse(Config *c, const char *text, size_t n);
/* Records a problem found while applying the settings (counted like a bad line). */
void config_error(Config *c, int line, const char *msg);
/* $XDG_CONFIG_HOME/xted or ~/.config/xted (malloc'ed), NULL if neither is known. An older
 * folder called "ked" is used when it is the only one that exists. */
char *config_dir(void);
/* Reads dir/config if it exists. Returns 1 if a file was read. */
int config_load(Config *c, const char *dir);
/* The same for any file (a project's .xted). */
int config_load_file(Config *c, const char *path);
/* The settings that apply to a language (any case; NULL = plain text): the defaults, then the
 * top-level values, then the language's own section. */
LangCfg config_lang(const Config *c, const char *lang);
/* Copies into d the values that s has set explicitly (s->set), over what d has. */
void config_merge(LangCfg *d, const LangCfg *s);

#endif
