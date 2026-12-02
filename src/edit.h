#ifndef XTED_EDIT_H
#define XTED_EDIT_H

#include "editor.h"

/* Editing commands on the editor state. Every command that changes the text
 * is one undo group, except typing/Backspace/Delete, which merge until
 * another kind of key closes the group (see handle_key in editor.c). */

/* ---- selection ---- */

/* True if the selection is not empty. */
int edit_sel_active(const Editor *e);
/* Ordered ends of the selection; only meaningful when it is active. */
void edit_sel_range(const Editor *e, size_t *y0, size_t *x0, size_t *y1, size_t *x1);
/* The part of line y that is selected in a view: bytes [from,to); *nl is set
 * when the selection goes on past the end of the line. Returns 0 if none. */
int edit_view_sel_line(const Buffer *b, const View *v, size_t y, size_t *from, size_t *to,
                       int *nl);
int edit_sel_line(const Editor *e, size_t y, size_t *from, size_t *to, int *nl);
/* Drops the selection, leaving the cursor at its start or end. */
void edit_sel_collapse(Editor *e, int to_end);
void edit_select_all(Editor *e);
void edit_select_line(Editor *e);
void edit_select_word(Editor *e);
/* Deletes the selection or, without one, the word (or the run of blanks before it, or of other
 * symbols) before / after the cursor; at the edge of a line joins it to the next one. */
void edit_delete_word_left(Editor *e);
void edit_delete_word_right(Editor *e);
/* Upper case, lower case and an upper case initial for each word, of the selection or, without
 * one, of the word at the cursor. The cursor and the selection stay where they are. */
void edit_upper_case(Editor *e);
void edit_lower_case(Editor *e);
void edit_title_case(Editor *e);

/* ---- typing; a selection is replaced ---- */

void edit_insert_cp(Editor *e, uint32_t cp);
/* As edit_insert_cp, over the character under the cursor (overwrite mode). */
void edit_overtype_cp(Editor *e, uint32_t cp);

/* Markdown (only in a Markdown document): bold, italic and inline code around the selection
 * (off when it has them), a fenced block on several lines, the heading of the lines (h0: none),
 * a link, "- " on the lines. */
void edit_md_bold(Editor *e);
void edit_md_italic(Editor *e);
void edit_md_code(Editor *e);
void edit_md_h0(Editor *e);
void edit_md_h1(Editor *e);
void edit_md_h2(Editor *e);
void edit_md_h3(Editor *e);
void edit_md_h4(Editor *e);
void edit_md_h5(Editor *e);
void edit_md_h6(Editor *e);
void edit_md_link(Editor *e);
void edit_md_list(Editor *e);
/* A typed character with the automatic pairs (see autopair): an opening bracket or quote adds
 * the closing one, a closing one already there is stepped over, a selection is wrapped.
 * Returns 1 if it handled the character; otherwise the caller inserts it. */
int edit_type(Editor *e, uint32_t cp);
/* Backspace inside an empty pair, "(|)", removes both characters. Returns 1 if it did. */
int edit_backspace_pair(Editor *e);
/* Keeps the indentation of the current line, up to the cursor. */
void edit_newline(Editor *e);
void edit_backspace(Editor *e);
void edit_delete(Editor *e);
/* Tab indents the selected lines, or inserts a tab without selection. */
void edit_tab(Editor *e);
/* Rewrites the indentation of all lines with tab characters (cols_per_tab columns each) or with
 * spaces, keeping its width. Returns how many lines changed. One undo step. */
size_t edit_convert_indent(Editor *e, int to_tabs, size_t cols_per_tab);
/* Removes one tab (or up to tabw spaces) from the start of the selected lines. */
void edit_dedent(Editor *e);

/* ---- clipboard ---- */

/* Without a selection, copy and cut take the whole line. */
void edit_copy(Editor *e);
void edit_cut(Editor *e);
void edit_paste(Editor *e);
/* Replaces the text of the last paste with the next older kill ring entry. */
void edit_paste_older(Editor *e);
/* The system clipboard, if it has a text copied elsewhere, on top of the kill ring. */
void edit_clip_sync(Editor *e);
/* Pastes entry idx of the kill ring, which becomes the latest (system clipboard too). */
void edit_paste_entry(Editor *e, size_t idx);
/* Text from a bracketed paste: no autoindent, control characters dropped. */
void edit_paste_text(Editor *e, const char *s, size_t n);

void edit_undo(Editor *e);
void edit_redo(Editor *e);

/* ---- lines (the lines touched by the selection, or the cursor line) ---- */

void edit_move_lines(Editor *e, int down);
void edit_duplicate_lines(Editor *e, int down);
void edit_delete_lines(Editor *e);
/* Joins each line of the selection with the next one (the cursor line if none). */
void edit_join_lines(Editor *e);

/* Replaces the text from byte from_x of the cursor line up to the cursor with s. */
void edit_replace_word(Editor *e, size_t from_x, const char *s, size_t n);

/* Like edit_replace_word for a class chosen in the suggestions; in a PHP file also adds the
 * "use fq;" statement when the class is not yet imported (fq NULL: just the word). One undo step. */
void edit_replace_class(Editor *e, size_t from_x, const char *s, size_t n, const char *fq);

/* Puts text (malloc'ed, taken over) in the kill ring and the system clipboard. */
void edit_store_clip(Editor *e, char *text, size_t n, const char *verb);

/* Alt+K: asks for a shell command, pipes the selection (or the whole text) through it and
 * replaces it with the output. Nothing changes if the command fails. */
void edit_filter(Editor *e);
/* The same with the command given. */
void edit_filter_cmd(Editor *e, const char *cmd);

/* Strips trailing blanks from every line of d (one undo step; before saving). */
void edit_trim_trailing(Editor *e, Doc *d);

/* Replaces the word before the cursor (from byte from_x) with a snippet body (vsc: written as in
 * VS Code) and starts its session at the first stop; selected is what $TM_SELECTED_TEXT gives
 * (may be NULL). */
void edit_expand_snippet(Editor *e, size_t from_x, const char *body, int vsc,
                         const char *selected);
/* After an edit in the current stop of the session: its mirrors show the same text. */
void edit_snip_mirror(Editor *e);
/* Moves to stop idx of the running session (a choice opens the popup on its items); the last one
 * ends the session. */
void edit_snip_goto(Editor *e, size_t idx);
/* Puts item (of the choice of the current stop) in the stop and its mirrors, then goes on. */
void edit_snip_choose(Editor *e, const char *item);

/* Comments (or uncomments) the selected lines, or the cursor line, with the
 * markers of the document's language. */
void edit_toggle_comment(Editor *e);

#endif
