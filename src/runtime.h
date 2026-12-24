#ifndef INA_RUNTIME_H
#define INA_RUNTIME_H
#include <stddef.h>
/* Registry of host implementations for imported guest symbols.
   Returns NULL when the symbol is not implemented yet. */
void *ina_lookup_symbol(const char *name);
void ina_tls_register(const void *template_data, size_t size);
#endif
