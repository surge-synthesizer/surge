/*
 * Surge XT - a free and open source hybrid synthesizer,
 * built by Surge Synth Team
 *
 * Learn more at https://surge-synthesizer.github.io/
 *
 * Copyright 2018-2026, various authors, as described in the GitHub
 * transaction log.
 *
 * Surge XT is released under the GNU General Public Licence v3
 * or later (GPL-3.0-or-later). The license is found in the "LICENSE"
 * file in the root of this repository, or at
 * https://www.gnu.org/licenses/gpl-3.0.en.html
 *
 * Surge was a commercial product from 2004-2018, copyright and ownership
 * held by Claes Johanson at Vember Audio during that period.
 * Claes made Surge open source in September 2018.
 *
 * All source for Surge XT is available at
 * https://github.com/surge-synthesizer/surge
 */

/*
 * Calls a CLAP's thread-safe create_plugin on a worker while the main thread pumps
 * messages, to find constructors which race their own async updates.
 *
 * surge-clap-create-race [iterations] [path to the clap binary]
 */
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <iostream>
#include <string>
#include <thread>

#include <clap/clap.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#endif

namespace
{
std::atomic<int> currentIteration{0};
std::atomic<bool> insideCreate{false};

const clap_plugin_entry *loadEntry(const char *path)
{
#if defined(_WIN32)
    auto library = LoadLibraryA(path);
    if (!library)
    {
        std::cerr << "LoadLibrary failed with " << GetLastError() << std::endl;
        return nullptr;
    }
    return reinterpret_cast<const clap_plugin_entry *>(GetProcAddress(library, "clap_entry"));
#else
    auto library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!library)
    {
        std::cerr << dlerror() << std::endl;
        return nullptr;
    }
    return static_cast<const clap_plugin_entry *>(dlsym(library, "clap_entry"));
#endif
}

void pumpMessages()
{
#if defined(_WIN32)
    MSG message;
    while (PeekMessage(&message, nullptr, 0, 0, PM_REMOVE))
    {
        TranslateMessage(&message);
        DispatchMessage(&message);
    }
#else
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, true);
#endif
}

[[noreturn]] void reportAndAbort()
{
    std::cerr << "TERMINATED at iteration " << currentIteration
              << (insideCreate ? ", inside create_plugin" : ", outside create_plugin");
    if (auto active = std::current_exception())
    {
        try
        {
            std::rethrow_exception(active);
        }
        catch (const std::exception &e)
        {
            std::cerr << ": " << e.what();
        }
        catch (...)
        {
            std::cerr << ": unknown exception";
        }
    }
    std::cerr << std::endl;
    std::abort();
}
} // namespace

int main(int argc, char **argv)
{
    const int iterations = argc > 1 ? std::atoi(argv[1]) : 1000;
    const char *path = argc > 2 ? argv[2] : SURGE_FX_CLAP_BINARY;

    if (iterations <= 0)
    {
        std::cerr << "Usage: " << argv[0] << " [iterations] [path to the clap binary]" << std::endl;
        return 2;
    }

    std::set_terminate(reportAndAbort);

    auto entry = loadEntry(path);
    if (!entry || !entry->init(path))
    {
        std::cerr << "Unable to load " << path << std::endl;
        return 2;
    }

    auto factory =
        static_cast<const clap_plugin_factory *>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    if (!factory || factory->get_plugin_count(factory) == 0)
    {
        std::cerr << "No plugins in " << path << std::endl;
        return 2;
    }

    clap_host host{};
    host.clap_version = CLAP_VERSION;
    host.name = "surge-clap-create-race";
    host.vendor = "Surge Synth Team";
    host.url = "https://surge-synth-team.org/";
    host.version = "1";
    host.get_extension = [](const clap_host *, const char *) -> const void * { return nullptr; };
    host.request_restart = [](const clap_host *) {};
    host.request_process = [](const clap_host *) {};
    host.request_callback = [](const clap_host *) {};

    const std::string pluginID = factory->get_plugin_descriptor(factory, 0)->id;

    // keeps this thread as the juce message thread for the whole run
    auto resident = factory->create_plugin(factory, &host, pluginID.c_str());
    if (!resident || !resident->init(resident))
    {
        std::cerr << "Unable to create " << pluginID << std::endl;
        return 2;
    }

    std::atomic<const clap_plugin *> handoff{nullptr};
    std::atomic<bool> finished{false};
    std::atomic<bool> createFailed{false};

    std::thread worker([&]() {
        for (int i = 1; i <= iterations; ++i)
        {
            currentIteration = i;
            insideCreate = true;
            auto created = factory->create_plugin(factory, &host, pluginID.c_str());
            insideCreate = false;

            if (!created)
            {
                createFailed = true;
                break;
            }

            handoff = created;
            while (handoff)
                std::this_thread::yield();
        }
        finished = true;
    });

    bool initFailed{false};
    while (!finished)
    {
        pumpMessages();

        // init and destroy are main thread only in clap
        if (auto created = handoff.load())
        {
            initFailed = !created->init(created) || initFailed;
            created->destroy(created);
            handoff = nullptr;
        }
    }
    worker.join();

    resident->destroy(resident);
    entry->deinit();

    if (createFailed || initFailed)
    {
        std::cerr << "Plugin failed to create or init" << std::endl;
        return 1;
    }

    std::cout << "Survived " << iterations << " creations of " << pluginID << std::endl;
    return 0;
}
