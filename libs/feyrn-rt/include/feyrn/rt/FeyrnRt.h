#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*fy_rt_output_fn)(const char* line, void* user_data);

void fy_rt_set_output_sink(fy_rt_output_fn fn, void* user_data);

void fy_rt_print_i64(int64_t value);
void fy_rt_print_f64(double value);
void fy_rt_print_bool(int32_t value);
void fy_rt_print_cstr(const char* value);

int64_t fy_rt_pow_i64(int64_t base, int64_t exp);
int64_t fy_rt_now_nanos(void);
void fy_rt_trap_div0(void);
void fy_rt_trap_stack_overflow(void);

int32_t fy_rt_exec_fbc(const uint8_t* fbc_bytes, size_t fbc_len, const char* entry_name);
int32_t fy_rt_exec_fbc_args(const uint8_t* fbc_bytes, size_t fbc_len, const char* entry_name, int argc, char** argv);

#ifdef __cplusplus
}
#endif
