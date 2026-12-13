#include "commands.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cursors.h"
#include "edit.h"
#include "find.h"
#include "i18n.h"
#include "fold.h"
#include "run.h"

static void c_find(Editor *e) { find_open(e, 0); }
static void c_replace(Editor *e) { find_open(e, 1); }
static void c_next(Editor *e) { find_next(e, 1); }
static void c_prev(Editor *e) { find_next(e, 0); }
static void c_move_up(Editor *e) { edit_move_lines(e, 0); }
static void c_move_down(Editor *e) { edit_move_lines(e, 1); }
static void c_dup_up(Editor *e) { edit_duplicate_lines(e, 0); }
static void c_dup_down(Editor *e) { edit_duplicate_lines(e, 1); }
static void c_tag(Editor *e) { find_tag(e); }
static void c_cur_up(Editor *e) { cur_add_vertical(e, 0); }
static void c_cur_down(Editor *e) { cur_add_vertical(e, 1); }
static void c_next_err(Editor *e) { run_next_error(e); }
static void c_prev_err(Editor *e) { run_prev_error(e); }

const Command commands[] = {
    { "save", N_("Save"), "ctrl+s", editor_cmd_save, 0, 0, G_FILE, ST_NONE },
    { "save_as", N_("Save as"), "alt+s", editor_cmd_save_as, 0, 0, G_FILE, ST_NONE },
    { "save_all", N_("Save all"), "alt+a", editor_cmd_save_all, 0, 0, G_FILE, ST_NONE },
    { "save_no_format", N_("Save without formatting"), "", editor_cmd_save_no_format, 0, 0, G_FILE,
      ST_NONE },
    { "save_encoding", N_("Save with encoding"), "", editor_cmd_save_encoding, 0, 0, G_FILE,
      ST_NONE },
    { "reopen_encoding", N_("Reopen with encoding"), "", editor_cmd_reopen_encoding, 0, 0, G_FILE,
      ST_NONE },
    { "format", N_("Format document"), "alt+shift+f", editor_cmd_format, 1, 0, G_FILE, ST_NONE },
    { "formatter", N_("Formatter…"), "", editor_cmd_formatter, 0, 0, G_FILE, ST_NONE },
    { "new_file", N_("New file"), "ctrl+n", editor_cmd_new_file, 0, 0, G_FILE, ST_NONE },
    { "open", N_("Open file"), "ctrl+o", editor_cmd_open, 0, 0, G_FILE, ST_NONE },
    { "quick_open", N_("Quick open"), "ctrl+p", editor_cmd_quick_open, 0, 0, G_FILE, ST_NONE },
    { "recent_files", N_("Recent files"), "alt+shift+p", editor_cmd_recent, 0, 0, G_FILE, ST_NONE },
    { "recover_files", N_("Recover files"), "", editor_cmd_recover_files, 0, 0, G_FILE, ST_NONE },
    { "quit", N_("Quit"), "ctrl+q", editor_cmd_quit, 0, 0, G_FILE, ST_NONE },
    { "buffers", N_("List buffers"), "ctrl+e", editor_cmd_buffers, 0, 0, G_BUFFERS, ST_NONE },
    { "close_buffer", N_("Close buffer"), "ctrl+w", editor_cmd_close_buffer, 0, 0, G_BUFFERS, ST_NONE },
    { "next_buffer", N_("Next buffer"), "alt+.", editor_cmd_next_buffer, 0, 0, G_BUFFERS, ST_NONE },
    { "prev_buffer", N_("Previous buffer"), "alt+,", editor_cmd_prev_buffer, 0, 0, G_BUFFERS, ST_NONE },
    { "buffer_1", N_("Buffer 1"), "alt+1", editor_cmd_buffer_1, 0, 0, G_BUFFERS,
      ST_NONE },
    { "buffer_2", N_("Buffer 2"), "alt+2", editor_cmd_buffer_2, 0, 0, G_BUFFERS,
      ST_NONE },
    { "buffer_3", N_("Buffer 3"), "alt+3", editor_cmd_buffer_3, 0, 0, G_BUFFERS,
      ST_NONE },
    { "buffer_4", N_("Buffer 4"), "alt+4", editor_cmd_buffer_4, 0, 0, G_BUFFERS,
      ST_NONE },
    { "buffer_5", N_("Buffer 5"), "alt+5", editor_cmd_buffer_5, 0, 0, G_BUFFERS,
      ST_NONE },
    { "buffer_6", N_("Buffer 6"), "alt+6", editor_cmd_buffer_6, 0, 0, G_BUFFERS,
      ST_NONE },
    { "buffer_7", N_("Buffer 7"), "alt+7", editor_cmd_buffer_7, 0, 0, G_BUFFERS,
      ST_NONE },
    { "buffer_8", N_("Buffer 8"), "alt+8", editor_cmd_buffer_8, 0, 0, G_BUFFERS,
      ST_NONE },
    { "buffer_last", N_("Last buffer"), "alt+9", editor_cmd_buffer_last, 0, 0, G_BUFFERS,
      ST_NONE },
    { "split_v", N_("Split pane vertically"), "alt+\\", editor_cmd_split_v, 0, 0, G_BUFFERS, ST_NONE },
    { "split_h", N_("Split pane horizontally"), "alt+-", editor_cmd_split_h, 0, 0, G_BUFFERS, ST_NONE },
    { "resize_mode", N_("Resize panes"), "alt+e", editor_cmd_resize_mode, 0, 0, G_BUFFERS, ST_NONE },
    { "equalize_wins", N_("Equalize panes"), "", editor_cmd_equalize, 0, 0, G_BUFFERS, ST_NONE },
    { "close_win", N_("Close pane"), "alt+q", editor_cmd_close_win, 0, 0, G_BUFFERS, ST_NONE },
    { "next_win", N_("Next pane"), "alt+o", editor_cmd_next_win, 0, 0, G_BUFFERS, ST_NONE },
    { "prev_win", N_("Previous pane"), "alt+left", editor_cmd_prev_win, 0, 0, G_BUFFERS, ST_NONE },
    { "toggle_tree", N_("Show/hide file browser"), "ctrl+b", editor_cmd_toggle_tree, 0, 0, G_BUFFERS, ST_NONE },
    { "find", N_("Find"), "ctrl+f", c_find, 0, 0, G_SEARCH, ST_NONE },
    { "replace", N_("Replace"), "ctrl+r", c_replace, 1, 0, G_SEARCH, ST_NONE },
    { "find_files", N_("Find in files"), "alt+f", find_files_open, 0, 0, G_SEARCH, ST_NONE },
    { "find_next", N_("Next match"), "f3", c_next, 0, 0, G_SEARCH, ST_NONE },
    { "find_prev", N_("Previous match"), "shift+f3", c_prev, 0, 0, G_SEARCH, ST_NONE },
    { "goto_line", N_("Go to line"), "ctrl+g", find_goto, 0, 0, G_SEARCH, ST_NONE },
    { "line_start", N_("Start of line"), "home", editor_cmd_line_start, 0, 0, G_SEARCH,
      ST_NONE },
    { "line_end", N_("End of line"), "end", editor_cmd_line_end, 0, 0, G_SEARCH, ST_NONE },
    { "file_start", N_("Start of file"), "ctrl+home", editor_cmd_file_start, 0, 0, G_SEARCH,
      ST_NONE },
    { "file_end", N_("End of file"), "ctrl+end", editor_cmd_file_end, 0, 0, G_SEARCH, ST_NONE },
    { "symbols", N_("Go to symbol"), "ctrl+t", editor_cmd_symbols, 0, 0, G_SEARCH, ST_NONE },
    { "goto_tag", N_("Go to definition"), "f12", c_tag, 0, 0, G_SEARCH, ST_NONE },
    { "match", N_("Matching bracket"), "alt+m", editor_cmd_match, 0, 0, G_SEARCH, ST_NONE },
    { "jump_back", N_("Go back"), "alt+shift+left", editor_cmd_jump_back, 0, 0, G_SEARCH, ST_NONE },
    { "jump_forward", N_("Go forward"), "alt+shift+right", editor_cmd_jump_forward, 0, 0, G_SEARCH,
      ST_NONE },
    { "undo", N_("Undo"), "ctrl+z", edit_undo, 1, 0, G_EDIT, ST_NONE },
    { "redo", N_("Redo"), "ctrl+y", edit_redo, 1, 0, G_EDIT, ST_NONE },
    { "select_all", N_("Select all"), "ctrl+a", edit_select_all, 0, 0, G_EDIT, ST_NONE },
    { "select_line", N_("Select line"), "alt+l", edit_select_line, 0, 0, G_EDIT, ST_NONE },
    { "select_word", N_("Select word"), "alt+w", edit_select_word, 0, 0, G_EDIT, ST_NONE },
    { "select_mode", N_("Selection mode"), "ctrl+space", editor_cmd_select_mode, 0, 0, G_EDIT,
      ST_NONE },
    { "select_home", N_("Select to line start"), "shift+home", editor_cmd_select_home, 0, 0,
      G_EDIT, ST_NONE },
    { "select_end", N_("Select to line end"), "shift+end", editor_cmd_select_end, 0, 0, G_EDIT,
      ST_NONE },
    { "copy", N_("Copy"), "ctrl+c", edit_copy, 0, 0, G_EDIT, ST_NONE },
    { "cut", N_("Cut"), "ctrl+x", edit_cut, 1, 0, G_EDIT, ST_NONE },
    { "paste", N_("Paste"), "ctrl+v", edit_paste, 1, 0, G_EDIT, ST_NONE },
    { "paste_older", N_("Paste previous entry"), "alt+v", edit_paste_older, 1, 0, G_EDIT, ST_NONE },
    { "clip_history", N_("Clipboard history"), "alt+shift+v", editor_cmd_clip_history, 0, 0,
      G_EDIT, ST_NONE },
    { "clip_clear", N_("Clear clipboard history"), "", editor_cmd_clip_clear, 0, 0, G_EDIT,
      ST_NONE },
    { "delete_lines", N_("Delete lines"), "ctrl+k", edit_delete_lines, 1, 0, G_EDIT, ST_NONE },
    { "join_lines", N_("Join lines"), "ctrl+j", edit_join_lines, 1, 0, G_EDIT, ST_NONE },
    { "delete_word_left", N_("Delete previous word"), "ctrl+backspace", edit_delete_word_left, 1, 0,
      G_EDIT, ST_NONE },
    { "delete_word_right", N_("Delete next word"), "ctrl+del", edit_delete_word_right, 1, 0,
      G_EDIT, ST_NONE },
    { "upper_case", N_("Upper case"), "alt+shift+u", edit_upper_case, 1, 0, G_EDIT, ST_NONE },
    { "lower_case", N_("Lower case"), "alt+shift+l", edit_lower_case, 1, 0, G_EDIT, ST_NONE },
    { "title_case", N_("Capitalize words"), "", edit_title_case, 1, 0, G_EDIT, ST_NONE },
    { "move_up", N_("Move line up"), "alt+up", c_move_up, 1, 1, G_EDIT, ST_NONE },
    { "move_down", N_("Move line down"), "alt+down", c_move_down, 1, 1, G_EDIT, ST_NONE },
    { "duplicate_up", N_("Duplicate line above"), "", c_dup_up, 1, 1, G_EDIT, ST_NONE },
    { "duplicate_down", N_("Duplicate line below"), "alt+y", c_dup_down, 1, 1, G_EDIT, ST_NONE },
    { "comment", N_("Toggle comment"), "alt+/", edit_toggle_comment, 1, 0, G_EDIT, ST_NONE },
    { "filter", N_("Filter through a command"), "alt+k", editor_cmd_filter_list, 1, 0, G_EDIT,
      ST_NONE },
    { "snippet_insert", N_("Insert snippet"), "", editor_cmd_snippet_insert, 1, 0, G_EDIT,
      ST_NONE },
    { "snippet_from_selection", N_("Snippet from selection"), "",
      editor_cmd_snippet_from_selection, 0, 0, G_EDIT, ST_NONE },
    { "snippet_edit", N_("Edit snippets"), "", editor_cmd_snippet_edit, 0, 0, G_EDIT, ST_NONE },
    { "snippet_copy", N_("Copy a built-in snippet"), "", editor_cmd_snippet_copy, 0, 0, G_EDIT,
      ST_NONE },
    { "macro_record", N_("Record macro"), "f9", editor_cmd_macro_record, 0, 0, G_EDIT, ST_NONE },
    { "macro_play", N_("Play macro"), "shift+f9", editor_cmd_macro_play, 0, 0, G_EDIT, ST_NONE },
    { "macro_repeat", N_("Play macro several times…"), "", editor_cmd_macro_repeat, 0, 0, G_EDIT,
      ST_NONE },
    { "macro_lines", N_("Play macro on each selected line"), "", editor_cmd_macro_lines, 0, 0,
      G_EDIT, ST_NONE },
    { "macro_save", N_("Save macro…"), "", editor_cmd_macro_save, 0, 0, G_EDIT, ST_NONE },
    { "macro_list", N_("Macros…"), "", editor_cmd_macro_list, 0, 0, G_EDIT, ST_NONE },
    { "indent_to_spaces", N_("Convert indentation to spaces"), "", editor_cmd_indent_to_spaces, 1, 0, G_EDIT, ST_NONE },
    { "indent_to_tabs", N_("Convert indentation to tabs"), "", editor_cmd_indent_to_tabs, 1, 0, G_EDIT, ST_NONE },
    { "cursor_next", N_("Add cursor at next occurrence"), "ctrl+d", cur_add_next, 0, 0, G_BLOCKS, ST_NONE },
    { "cursor_all", N_("Add cursors at all occurrences"), "alt+d", cur_add_all, 0, 0, G_BLOCKS, ST_NONE },
    { "cursor_above", N_("Add cursor above"), "alt+shift+up", c_cur_up, 0, 1, G_BLOCKS, ST_NONE },
    { "cursor_below", N_("Add cursor below"), "alt+shift+down", c_cur_down, 0, 1, G_BLOCKS, ST_NONE },
    { "fold", N_("Fold/unfold block"), "alt+z", fold_toggle, 0, 0, G_BLOCKS, ST_NONE },
    { "fold_all", N_("Fold all"), "", fold_all, 0, 0, G_BLOCKS, ST_NONE },
    { "unfold_all", N_("Unfold all"), "", unfold_all, 0, 0, G_BLOCKS, ST_NONE },
    { "run", N_("Run command"), "alt+r", editor_cmd_run_list, 0, 0, G_RUN, ST_NONE },
    { "run_again", N_("Repeat last command"), "f5", run_again, 0, 0, G_RUN, ST_NONE },
    { "run_stop", N_("Stop command"), "shift+f5", run_stop, 0, 0, G_RUN, ST_NONE },
    { "next_error", N_("Next error"), "f8", c_next_err, 0, 0, G_RUN, ST_NONE },
    { "prev_error", N_("Previous error"), "shift+f8", c_prev_err, 0, 0, G_RUN, ST_NONE },
    { "git_refresh", N_("Refresh Git markers"), "", editor_cmd_git, 0, 0, G_RUN, ST_NONE },
    { "git_blame", N_("Who changed this line (Git blame)"), "alt+shift+b", editor_cmd_git_blame,
      0, 0, G_RUN, ST_NONE },
    { "git_diff", N_("Compare with the last commit (Git)"), "alt+shift+d", editor_cmd_git_diff,
      0, 0, G_RUN, ST_NONE },
    { "ai_ask", N_("Change with the AI…"), "f2", editor_cmd_ai_ask, 0, 0, G_AI, ST_NONE },
    { "ai_chat", N_("AI chat"), "shift+f2", editor_cmd_ai_chat, 0, 0, G_AI, ST_NONE },
    { "ai_explain", N_("Explain with the AI"), "", editor_cmd_ai_explain, 0, 0, G_AI, ST_NONE },
    { "ai_document", N_("Document with the AI"), "", editor_cmd_ai_document, 0, 0, G_AI,
      ST_NONE },
    { "ai_fix", N_("Fix the error with the AI"), "", editor_cmd_ai_fix, 0, 0, G_AI, ST_NONE },
    { "ai_new_chat", N_("New AI chat"), "", editor_cmd_ai_new_chat, 0, 0, G_AI, ST_NONE },
    { "ai_stop", N_("Stop the AI"), "", editor_cmd_ai_stop, 0, 0, G_AI, ST_NONE },
    { "ai_model", N_("AI model…"), "", editor_cmd_ai_model, 0, 0, G_AI, ST_NONE },
    { "ai_chat_side", N_("AI chat beside the text"), "f4", editor_cmd_ai_chat_side, 0, 0, G_AI,
      ST_AISIDE },
    { "help", N_("Help"), "f1", editor_cmd_help, 0, 0, G_OTHER, ST_NONE },
    { "about", N_("About xted"), "", editor_cmd_about, 0, 0, G_OTHER, ST_NONE },
    { "check_updates", N_("Check for updates"), "", editor_cmd_check_updates, 0, 0, G_OTHER,
      ST_NONE },
    { "json_check", N_("Check JSON"), "", editor_cmd_json_check, 0, 0, G_OTHER, ST_NONE },
    { "json_format", N_("Format JSON"), "", editor_cmd_json_format, 1, 0, G_OTHER, ST_NONE },
    { "json_compact", N_("Compact JSON"), "", editor_cmd_json_compact, 1, 0, G_OTHER, ST_NONE },
    { "palette", N_("Command palette"), "alt+x", editor_cmd_palette, 0, 0, G_OTHER, ST_NONE },
    { "menu", N_("Menu bar: open"), "f10", editor_cmd_menu, 0, 0, G_OTHER, ST_NONE },
    { "redraw", N_("Redraw screen"), "ctrl+l", editor_cmd_redraw, 0, 0, G_OTHER, ST_NONE },
    { "hex", N_("Hex view (and back to text)"), "alt+shift+h", editor_cmd_hex, 0, 0, G_OTHER,
      ST_NONE },
    { "hex_compare", N_("Compare with… (hex)"), "", editor_cmd_hex_compare, 0, 0, G_OTHER,
      ST_NONE },
    { "hex_compare_list", N_("List of the differences (hex)"), "", editor_cmd_hex_compare_list, 0,
      0, G_OTHER, ST_NONE },
    { "md_preview", N_("Markdown preview"), "alt+u", editor_cmd_md_preview, 0, 0, G_MARKDOWN, ST_NONE },
    { "md_bold", N_("Bold"), "alt+b", edit_md_bold, 1, 0, G_MARKDOWN, ST_NONE },
    { "md_italic", N_("Italic"), "alt+i", edit_md_italic, 1, 0, G_MARKDOWN, ST_NONE },
    { "md_code", N_("Code"), "alt+c", edit_md_code, 1, 0, G_MARKDOWN, ST_NONE },
    { "md_link", N_("Link"), "ctrl+u", edit_md_link, 1, 0, G_MARKDOWN, ST_NONE },
    { "md_list", N_("Bulleted list"), "alt+h", edit_md_list, 1, 0, G_MARKDOWN, ST_NONE },
    { "md_h1", N_("Heading 1"), "alt+!", edit_md_h1, 1, 0, G_MARKDOWN, ST_NONE },
    { "md_h2", N_("Heading 2"), "alt+\"", edit_md_h2, 1, 0, G_MARKDOWN, ST_NONE },
    { "md_h3", N_("Heading 3"), "alt+£", edit_md_h3, 1, 0, G_MARKDOWN, ST_NONE },
    { "md_h4", N_("Heading 4"), "alt+$", edit_md_h4, 1, 0, G_MARKDOWN, ST_NONE },
    { "md_h5", N_("Heading 5"), "alt+%", edit_md_h5, 1, 0, G_MARKDOWN, ST_NONE },
    { "md_h6", N_("Heading 6"), "alt+&", edit_md_h6, 1, 0, G_MARKDOWN, ST_NONE },
    { "md_h0", N_("Normal text"), "alt+=", edit_md_h0, 1, 0, G_MARKDOWN, ST_NONE },
    { "toggle_mouse", N_("Toggle mouse"), "", editor_cmd_toggle_mouse, 0, 0, G_SETTINGS, ST_MOUSE },
    { "toggle_autosuggest", N_("Toggle autosuggest"), "", editor_cmd_toggle_autosuggest, 0, 0, G_SETTINGS, ST_SUGGEST },
    { "toggle_autopair", N_("Toggle auto-pairs"), "", editor_cmd_toggle_autopair, 0, 0, G_SETTINGS, ST_PAIR },
    { "toggle_numbers", N_("Line numbers"), "alt+g", editor_cmd_toggle_numbers, 0, 0, G_SETTINGS, ST_NUMBERS },
    { "toggle_overwrite", N_("Overwrite mode"), "ins", editor_cmd_toggle_overwrite, 0, 0, G_SETTINGS, ST_OVR },
    { "toggle_wrap", N_("Wrap long lines"), "alt+shift+z", editor_cmd_toggle_wrap, 0, 0, G_SETTINGS,
      ST_WRAP },
    { "toggle_invisibles", N_("Show invisible characters"), "alt+j", editor_cmd_toggle_invisibles, 0, 0,
      G_SETTINGS, ST_INVIS },
    { "toggle_git", N_("Toggle Git markers"), "", editor_cmd_toggle_git, 0, 0, G_SETTINGS, ST_GIT },
    { "toggle_scope", N_("Current function in the status bar"), "", editor_cmd_toggle_scope, 0, 0,
      G_SETTINGS, ST_SCOPE },
    { "toggle_menubar", N_("Menu bar"), "", editor_cmd_toggle_menubar, 0, 0, G_SETTINGS,
      ST_MENUBAR },
    { "toggle_recover", N_("Crash recovery copies"), "", editor_cmd_toggle_recover, 0, 0,
      G_SETTINGS, ST_RECOVER },
    { "toggle_update_check", N_("Check for updates at start"), "", editor_cmd_toggle_update_check,
      0, 0, G_SETTINGS, ST_UPDATE },
    { "toggle_clipboard", N_("Toggle system clipboard"), "", editor_cmd_toggle_clipboard, 0, 0, G_SETTINGS, ST_CLIP },
    { "indent_tabs", N_("Indentation: tab"), "", editor_cmd_indent_tabs, 0, 0, G_SETTINGS, ST_TABS },
    { "indent_spaces_2", N_("Indentation: 2 spaces"), "", editor_cmd_indent_spaces2, 0, 0, G_SETTINGS, ST_SP2 },
    { "indent_spaces_4", N_("Indentation: 4 spaces"), "", editor_cmd_indent_spaces4, 0, 0, G_SETTINGS, ST_SP4 },
    { "indent_spaces_8", N_("Indentation: 8 spaces"), "", editor_cmd_indent_spaces8, 0, 0, G_SETTINGS, ST_SP8 },
    { "indent_detect", N_("Detect indentation style"), "", editor_cmd_indent_detect, 0, 0, G_SETTINGS, ST_NONE },
    { "theme", N_("Change theme"), "alt+t", editor_cmd_theme, 0, 0, G_SETTINGS, ST_THEME },
    { "theme_edit", N_("Edit theme"), "", editor_cmd_theme_edit, 0, 0, G_SETTINGS, ST_NONE },
    { "colors", N_("Colors"), "", editor_cmd_colors, 0, 0, G_SETTINGS, ST_COLORS },
    { "glyphs", N_("Glyphs"), "", editor_cmd_glyphs, 0, 0, G_SETTINGS, ST_GLYPHS },
    { "keybar", N_("Key bar"), "", editor_cmd_keybar, 0, 0, G_SETTINGS, ST_KEYBAR },
    { "images", N_("Images"), "", editor_cmd_images, 0, 0, G_SETTINGS, ST_IMAGES },
    { "language", N_("Language"), "", editor_cmd_language, 0, 0, G_SETTINGS, ST_LANG },
    { "keyboard_shortcuts", N_("Keyboard shortcuts…"), "", editor_cmd_keys, 0, 0, G_SETTINGS,
      ST_NONE },
    { "save_settings", N_("Save settings…"), "", editor_cmd_save_settings, 0, 0, G_SETTINGS, ST_NONE },
};

const char *const command_groups[G_COUNT] = {
    N_("File"), N_("Buffers and panes"), N_("Search and go to"), N_("Edit"), N_("Cursors and blocks"), N_("Run"),
    N_("AI"), N_("Other"), N_("Markdown"),
    N_("Settings"),
};

const size_t ncommands = sizeof commands / sizeof commands[0];

void command_run(Editor *e, int idx)
{
    const Command *c;

    if (idx < 0 || (size_t)idx >= ncommands)
        return;
    c = &commands[idx];
    if (c->modifies && e->doc->readonly) {
        editor_set_err(e, MSG_TTL_MS, "%s", tr("File is read-only (Alt+S to save under another name)"));
        return;
    }
    buf_undo_close(e->buf);
    if (c->fn != edit_paste_older)
        e->paste_valid = 0;
    c->fn(e);
    if (!c->vertical)
        e->want_col = editor_cursor_col(e);
}

/* The place in the tab bar of a buffer command (Alt+1..Alt+9): 1..8, 0 for the last buffer,
 * -1 for any other command. */
static int buffer_place(int idx)
{
    const char *id = commands[idx].id;

    if (strncmp(id, "buffer_", 7) != 0)
        return -1;
    return strcmp(id + 7, "last") == 0 ? 0 : atoi(id + 7);
}

int command_hidden(const Editor *e, int idx)
{
    int n = buffer_place(idx);

    /* the last one only when Alt+1..Alt+8 do not reach it */
    return n > 0 ? (size_t)n > e->ndocs : n == 0 && e->ndocs < 9;
}

int command_state(const Editor *e, int idx, char *val, size_t n)
{
    int on, place = buffer_place(idx);

    if (place >= 0) {
        size_t i = place == 0 ? e->ndocs : (size_t)place;

        if (i == 0 || i > e->ndocs) {
            val[0] = '\0';
            return -1;
        }
        snprintf(val, n, "%s", doc_base_name(e->docs[i - 1]));
        return 2;
    }
    switch (commands[idx].state) {
    case ST_MOUSE: on = e->mouse_on; break;
    case ST_SUGGEST: on = e->doc->autosuggest; break;
    case ST_PAIR: on = e->doc->autopair; break;
    case ST_NUMBERS: on = e->doc->numbers; break;
    case ST_INVIS: on = e->doc->invisibles; break;
    case ST_OVR: on = e->overwrite; break;
    case ST_GIT: on = e->cfg.git != 0; break;
    case ST_SCOPE: on = e->cfg.current_function != 0; break;
    case ST_WRAP: on = e->doc->wrap; break;
    case ST_MENUBAR: on = e->cfg.menubar != 0; break;
    case ST_RECOVER: on = e->cfg.recover != 0; break;
    case ST_UPDATE: on = e->cfg.update_check != 0; break;
    case ST_AISIDE: on = e->cfg.ai_side == 1; break;
    case ST_CLIP: on = e->clipboard_osc52; break;
    case ST_TABS: on = !e->doc->expand_tab; break;
    case ST_SP2: on = e->doc->expand_tab && e->doc->indent_w == 2; break;
    case ST_SP4: on = e->doc->expand_tab && e->doc->indent_w == 4; break;
    case ST_SP8: on = e->doc->expand_tab && e->doc->indent_w == 8; break;
    case ST_THEME:
        snprintf(val, n, "%s", e->theme->name);
        return 2;
    case ST_LANG:
        snprintf(val, n, "%s", i18n_name());
        return 2;
    case ST_COLORS:
        editor_colors_label(e, val, n);
        return 2;
    case ST_GLYPHS:
        snprintf(val, n, "%s", editor_glyphs_name(e->glyphs));
        return 2;
    case ST_KEYBAR:
        snprintf(val, n, "%s", editor_keybar_name(e->keybar));
        return 2;
    case ST_IMAGES:
        editor_images_label(e, val, n);
        return 2;
    default:
        val[0] = '\0';
        return -1;
    }
    if (commands[idx].state >= ST_TABS)
        snprintf(val, n, "%s", on ? tr("active") : "");
    else
        snprintf(val, n, "%s", on ? tr("on") : tr("off"));
    return on;
}
