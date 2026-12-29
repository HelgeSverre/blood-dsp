/*
 * Blood DSP — Clap-First Entry Export for `clap-wrapper` (CLAP / VST3 / AUv2)
 */

#include <clap/clap.h>
#include "blood_clap_entry.h"

extern "C" {
#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wattributes"
#endif

const CLAP_EXPORT struct clap_plugin_entry clap_entry = {
    CLAP_VERSION_INIT,
    blood_clap_entry_init,
    blood_clap_entry_deinit,
    blood_clap_entry_get_factory,
};

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
}
