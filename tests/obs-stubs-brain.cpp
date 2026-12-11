// Stand-ins for the libobs functions the plugin's side of the tracking core uses (src/x70-brain-host.cpp: loading a
// brain library), for the end-to-end test built with X70_VIA_BRAIN. On Linux, as OBS does it.
#include <obs-module.h>
#include <util/platform.h>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>

extern "C" {
void *os_dlopen(const char *path)
{
	return dlopen(path, RTLD_LAZY | RTLD_LOCAL);
}
void *os_dlsym(void *module, const char *func)
{
	return dlsym(module, func);
}
void os_dlclose(void *module)
{
	if (module)
		dlclose(module);
}
void bfree(void *p)
{
	free(p);
}
obs_module_t *obs_current_module(void)
{
	return nullptr;
}
char *obs_module_get_config_path(obs_module_t *, const char *file)
{
	return strdup(file); // not used: the test sets X70_BRAIN_DIR
}
}
