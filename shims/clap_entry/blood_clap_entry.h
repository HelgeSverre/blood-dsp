#ifndef BLOOD_CLAP_ENTRY_H
#define BLOOD_CLAP_ENTRY_H

#include <stdbool.h>
#include <clap/clap.h>

#ifdef __cplusplus
extern "C" {
#endif

bool CLAP_ABI blood_clap_entry_init(const char *plugin_path);
void CLAP_ABI blood_clap_entry_deinit(void);
const void *CLAP_ABI blood_clap_entry_get_factory(const char *factory_id);

#ifdef __cplusplus
}
#endif

#endif /* BLOOD_CLAP_ENTRY_H */
