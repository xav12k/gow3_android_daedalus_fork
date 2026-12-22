/* Stand-ins for the parts a test build leaves out (GPU library, codecs, audio, pad), so that the
 * rest of the runtime links on any PC. Used by tests/test_bionic_common.py. */
#include "runtime.h"
#include "gpu/gow3gpu.h"
uintptr_t gow3gpu_resolve(const char *name) { (void)name; return 0; }
int gow3gpu_text_input_begin(const char *text, const char *prompt) { (void)text; (void)prompt; return 0; }
int gow3gpu_text_input_poll(char *text, uint64_t size) { (void)text; (void)size; return 2; }
int gow3gpu_choice_begin(const char *title, const char *const *items, const char *const *images, int count, int focus) {
    (void)title; (void)items; (void)images; (void)count; (void)focus; return 0;
}
int gow3gpu_choice_poll(void) { return -2; }
void gow3gpu_choice_cancel(void) {}
uintptr_t runtime_ajm_resolve(const char *name) { (void)name; return 0; }
void runtime_ajm_report(void) {}
uintptr_t runtime_videodec_resolve(const char *name) { (void)name; return 0; }
uintptr_t runtime_audio_resolve(const char *name) { (void)name; return 0; }
void runtime_audio_report(void) {}
uintptr_t runtime_pad_resolve(const char *name) { (void)name; return 0; }
void runtime_pad_report(void) {}
