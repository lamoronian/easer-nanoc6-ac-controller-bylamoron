/* irdef C API: the interface used by the host tests and the Rust tool (FFI); it is host-only and calls hostLibProto(), so the firmware does not use it.
 * Every function returns 0 on success and non-zero on failure; on failure `err` (if errcap > 0) holds
 * "<code>: <message>", always NUL-terminated and truncated to errcap. Output buffers need room for the
 * terminating NUL; if they are too small the call fails with "buffer: ...". No exception crosses this
 * boundary (unexpected ones are reported as "internal: ...").
 * `frames_hex` is upper-case hex, frames separated by ';' (same as the capture files). State JSON:
 * {"field": true | integer | "enum name", ...}; a command is {"command":"name"}. */
#ifndef IRDEF_C_H_
#define IRDEF_C_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct irdef_model irdef_model;

/* Parses and validates a model definition. Returns NULL on failure (err filled). */
irdef_model* irdef_load(const char* model_json, char* err, size_t errcap);
/* Frees a model; NULL is allowed. */
void irdef_free(irdef_model* model);

int irdef_encode_state(const irdef_model* model, const char* state_json, char* frames_hex, size_t cap, char* err,
                       size_t errcap);
int irdef_encode_command(const irdef_model* model, const char* name, char* frames_hex, size_t cap, char* err,
                         size_t errcap);
/* Result is the state JSON, or {"command":"<name>"} for a command. */
int irdef_decode_frames(const irdef_model* model, const char* frames_hex, char* result_json, size_t cap, char* err,
                        size_t errcap);
/* Tries the state's protocol, then each command's protocol. `us` starts with a mark. */
int irdef_decode_wave(const irdef_model* model, const uint32_t* us, size_t n, char* frames_hex, size_t cap, char* err,
                      size_t errcap);
/* Writes up to `cap` durations to `us` and their count to `*n` (on a "buffer" error `*n` is the count needed). */
int irdef_encode_wave(const irdef_model* model, const char* frames_hex, uint32_t* us, size_t cap, size_t* n, char* err,
                      size_t errcap);
/* Overlays change_json on prev_json, applies the model's rules, returns the new state JSON. */
int irdef_apply_change(const irdef_model* model, const char* prev_json, const char* change_json, char* state_json,
                       size_t cap, char* err, size_t errcap);

#ifdef __cplusplus
}
#endif

#endif /* IRDEF_C_H_ */
