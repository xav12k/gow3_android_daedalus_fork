/* Stand-ins for the parts a test build leaves out (GPU library, codecs, audio, pad), so that the
 * rest of the runtime links on any PC. Used by tests/test_bionic_common.py and, with the loader,
 * tests/test_bionic_unknown_game.py. */
#include "runtime.h"
#include "gpu/gow3gpu.h"
uint64_t gow3gpu_draw_count(void) { return 0; }
unsigned gow3gpu_frame_limit(void) { return 30; }
void gow3gpu_cap_frame_rate(unsigned fps) { (void)fps; }
int gow3gpu_renderer_at_30(void) { return 0; }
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
void runtime_pad_presses(char *out, size_t size) { if (size) *out=0; }
unsigned runtime_pad_press_count(void) { return 0; }
#ifdef WITH_PROBE
int vulkan_smoke(void) { return 0; }
void gow3gpu_register_kernel(void) {}
int gow3gpu_init(const Gow3GpuConfig *config) { (void)config; return 1; }
int gow3gpu_handle_fault(void *context, void *address) { (void)context; (void)address; return 0; }
void gow3gpu_dump_guest_writes(void *context) { (void)context; }
unsigned gow3gpu_symbol_count(void) { return 0; }
uint64_t gow3gpu_flip_count(void) { return 0; }
ABI float gow3_orbs_gain(void *player, float requested) { (void)player; return requested; }
void gow3_orbs_status(int supported) { (void)supported; }
uintptr_t gow3_cheat_flag(unsigned id) { (void)id; return 0; }
uintptr_t gow3_actor_slots_address(void) { return 0; }
void gow3_actor_status(int supported) { (void)supported; }
void gow3_cheat_status(unsigned id) { (void)id; }
uintptr_t gow3_damage_multiplier(int taken) { (void)taken; return 0; }
uintptr_t gow3_orb_pickup_multiplier(unsigned kind) { (void)kind; return 0; }
void gow3_stat_multipliers_status(int damage, int orb_pickup) { (void)damage; (void)orb_pickup; }
#endif
__attribute__((weak)) void runtime_print_code(uint64_t from, uint64_t to) { (void)from; (void)to; } /* src/probe.c */
