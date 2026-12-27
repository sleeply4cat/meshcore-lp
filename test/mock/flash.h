#pragma once
#include <sys/mman.h>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <csetjmp>
#include <string>
#include "Adafruit_LittleFS.h"
#include "hal/nvmc.h"

using namespace Adafruit_LittleFS_Namespace;

static uint8_t* flash;
static long write_budget = -1;          // simulated power loss after N word writes / erases
static jmp_buf power_loss;

extern "C" void nvmc_erase_page(uint32_t addr) {
  if (write_budget == 0) longjmp(power_loss, 1);
  if (write_budget > 0) write_budget--;
  memset((void*)(uintptr_t)addr, 0xFF, NVMC_PAGE_SIZE);
}
extern "C" void nvmc_write_words(uint32_t addr, const uint32_t* data, uint32_t n) {
  for (uint32_t i = 0; i < n; i++) {
    if (write_budget == 0) longjmp(power_loss, 1);
    if (write_budget > 0) write_budget--;
    uint32_t* d = (uint32_t*)(uintptr_t)(addr + 4 * i);
    *d &= data[i];                       // NOR: bits can only be cleared
  }
}
extern "C" void sys_wdt_feed(void) {}

static void init_flash() {
  void* p = mmap((void*)0xED000, 0x7000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
  assert(p == (void*)0xED000);
  flash = (uint8_t*)p;
  memset(flash, 0xFF, 0x7000);
}
