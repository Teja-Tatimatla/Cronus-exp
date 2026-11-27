#pragma once

#include <stdint.h>

void* cr_memcpy(void* dest, const void* src, unsigned long n);
int cr_strcmp(const char* a, const char* b);
uint32_t cr_strlen(const char* s);
