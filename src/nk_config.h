/* Nuklear build options: the same in every file that includes nuklear.h. */
#define NK_INCLUDE_FIXED_TYPES
#define NK_INCLUDE_STANDARD_IO
#define NK_INCLUDE_STANDARD_VARARGS
#define NK_INCLUDE_DEFAULT_ALLOCATOR
#define NK_INCLUDE_VERTEX_BUFFER_OUTPUT
#define NK_INCLUDE_FONT_BAKING
#define NK_INCLUDE_DEFAULT_FONT
/* A key counts as pressed only when its state changes. Without this, the
 * backend's Ctrl+letter shortcuts (reported as "up" for a plain letter) fire
 * when a letter's down and up land in one frame: a fast "b" jumped the
 * cursor to the start of the line. */
#define NK_KEYSTATE_BASED_INPUT
