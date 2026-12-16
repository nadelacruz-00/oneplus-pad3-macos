// SPDX-License-Identifier: BSD-2-Clause-Patent
// Mesa's disk cache with the series (0054): the directory and the disabled state a process names stand where
// MESA_SHADER_CACHE_DIR and MESA_SHADER_CACHE_DISABLE stood when the Metal frontend set them without overwriting.
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <pwd.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define DETECT_OS_ANDROID 0
#define CACHE_DIR_NAME "mesa_shader_cache"
#define CACHE_DIR_NAME_SF "mesa_shader_cache_sf"
#define CACHE_DIR_NAME_DB "mesa_shader_cache_db"
enum disk_cache_type { DISK_CACHE_MULTI_FILE, DISK_CACHE_SINGLE_FILE, DISK_CACHE_DATABASE };

static const char *os_get_option(const char *name) { return getenv(name); }
static const char *os_get_option_secure(const char *name) { return getenv(name); }
static bool debug_get_bool_option(const char *name, bool fallback)
{
   const char *value = getenv(name);
   if (!value)
      return fallback;
   return !(!strcmp(value, "0") || !strcasecmp(value, "n") || !strcasecmp(value, "no") || !strcasecmp(value, "f") ||
            !strcasecmp(value, "false"));
}
static bool __normal_user(void) { return true; }
static void *ralloc_size(void *ctx, size_t size) { (void)ctx; return malloc(size); }
static void ralloc_free(void *ptr) { free(ptr); }
static char joined[8][256];
static unsigned joins;
static char *concatenate_and_mkdir(void *ctx, const char *path, const char *name, bool mkdir)
{
   (void)ctx; (void)mkdir;
   char *out = joined[joins++ % 8];
   snprintf(out, sizeof joined[0], "%s/%s", path, name);
   return out;
}

#include "disk_cache_process_dir.inc"

static const char *dir(void)
{
   return disk_cache_generate_cache_dir(NULL, "a830", "id", NULL, DISK_CACHE_MULTI_FILE, false);
}

int main(void)
{
   const char *names[] = {"MESA_SHADER_CACHE_DIR", "MESA_GLSL_CACHE_DIR", "XDG_CACHE_HOME", "MESA_SHADER_CACHE_DISABLE",
                          "MESA_GLSL_CACHE_DISABLE", "MESA_GLSL_DISABLE_IO_OPT"};
   for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++)
      unsetenv(names[i]);
   setenv("HOME", "/home", 1);

   // Nothing named: Mesa's own choice.
   assert(!strcmp(dir(), "/home/.cache/mesa_shader_cache") && disk_cache_enabled() && !disk_cache_process_dir());

   // A directory: taken ahead of MESA_GLSL_CACHE_DIR and the home directory, behind MESA_SHADER_CACHE_DIR.
   disk_cache_set_process_dir("/cache/ir3");
   assert(!strcmp(dir(), "/cache/ir3/mesa_shader_cache") && disk_cache_enabled());
   assert(!strcmp(disk_cache_process_dir(), "/cache/ir3"));
   setenv("MESA_GLSL_CACHE_DIR", "/glsl", 1);
   assert(!strcmp(dir(), "/cache/ir3/mesa_shader_cache"));
   setenv("MESA_SHADER_CACHE_DIR", "/env", 1);
   assert(!strcmp(dir(), "/env/mesa_shader_cache"));
   unsetenv("MESA_SHADER_CACHE_DIR");
   unsetenv("MESA_GLSL_CACHE_DIR");

   // None: the cache is off unless MESA_SHADER_CACHE_DISABLE says otherwise.
   disk_cache_set_process_dir(NULL);
   assert(!disk_cache_enabled() && !disk_cache_process_dir());
   setenv("MESA_GLSL_CACHE_DISABLE", "false", 1);
   assert(!disk_cache_enabled());
   setenv("MESA_SHADER_CACHE_DISABLE", "false", 1);
   assert(disk_cache_enabled());
   setenv("MESA_SHADER_CACHE_DISABLE", "true", 1);
   assert(!disk_cache_enabled());

   // A directory again: the cache is on.
   unsetenv("MESA_SHADER_CACHE_DISABLE");
   unsetenv("MESA_GLSL_CACHE_DISABLE");
   disk_cache_set_process_dir("/cache/ir3");
   assert(disk_cache_enabled());
   disk_cache_set_process_dir(NULL);
   return 0;
}
