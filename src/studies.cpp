// SPDX-License-Identifier: MIT
//
// Bundled presets (SPEC 8, Presets). They live inside the .clap, so the preset-discovery provider declares one
// location of kind PLUGIN (no path), lists each preset with a load key, and names the plug-in it belongs to. The host
// passes the load key back to clap.preset-load (Palette::preset). User presets are the host's business.
#include "plugin.h"
#include <cstring>
#include <new>
namespace palette
{
const Study studies[6] = {{"Ochre Keys", "ochre"},  {"Giverny Glass", "giverny"}, {"Florentine Strings", "florence"},
                          {"Delft Pluck", "delft"}, {"Montmartre Reed", "paris"}, {"Nocturne Choir", "nocturne"}};
namespace
{
const clap_preset_discovery_provider_descriptor_t kProvider = {
    CLAP_VERSION_INIT, "io.github.hdslave.palette.studies", "Studies", "hdslave"};

struct Provider
{
    clap_preset_discovery_provider_t clap;
    const clap_preset_discovery_indexer_t* indexer;
};

bool providerInit(const clap_preset_discovery_provider_t* p)
{
    const auto* indexer = static_cast<Provider*>(p->provider_data)->indexer;
    const clap_preset_discovery_location_t location = {CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT, "Palette",
                                                       CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr};
    return indexer->declare_location(indexer, &location);
}

void providerDestroy(const clap_preset_discovery_provider_t* p)
{
    delete static_cast<Provider*>(p->provider_data);
}

bool providerMetadata(const clap_preset_discovery_provider_t*, uint32_t kind, const char* location,
                      const clap_preset_discovery_metadata_receiver_t* receiver)
{
    if (kind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN || location)
        return false;
    const clap_universal_plugin_id_t synth = {"clap", "io.github.hdslave.palette"};
    for (uint32_t i = 0; i < 6; ++i)
    {
        if (!receiver->begin_preset(receiver, studies[i].name, studies[i].key))
            break;                                 // the host wants no more
        receiver->add_plugin_id(receiver, &synth); // only for Palette (a host lists it there alone)
        receiver->set_flags(receiver, CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT);
    }
    return true;
}

const void* providerExtension(const clap_preset_discovery_provider_t*, const char*)
{
    return nullptr;
}

uint32_t factoryCount(const clap_preset_discovery_factory_t*)
{
    return 1;
}

const clap_preset_discovery_provider_descriptor_t* factoryDescriptor(const clap_preset_discovery_factory_t*,
                                                                     uint32_t index)
{
    return index == 0 ? &kProvider : nullptr;
}

const clap_preset_discovery_provider_t* factoryCreate(const clap_preset_discovery_factory_t*,
                                                      const clap_preset_discovery_indexer_t* indexer, const char* id)
{
    if (!indexer || std::strcmp(id, kProvider.id) != 0)
        return nullptr;
    auto* p = new (std::nothrow) Provider{};
    if (!p)
        return nullptr;
    p->indexer = indexer;
    p->clap = {&kProvider, p, providerInit, providerDestroy, providerMetadata, providerExtension};
    return &p->clap;
}
} // namespace

const clap_preset_discovery_factory_t discovery = {factoryCount, factoryDescriptor, factoryCreate};

} // namespace palette
