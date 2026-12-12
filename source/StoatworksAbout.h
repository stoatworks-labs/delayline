/*
 * Stoatworks Labs - About window data for Delayline.
 *
 * PROVISIONAL HAND COPY, written 2026-12-12 from slitscan's generated one.
 * Delayline is not registered in the website's projects.json yet, so
 * stoatworks-backend/scripts/sync-about.py has never run against it. When it
 * is registered, the sync overwrites this file; until then it is edited here.
 * `guide` is empty because no user guide exists: the button is left out
 * rather than shown opening a 404 (StoatworksAboutLinks.h).
 *
 * `version` here is a fallback read from this repo's own manifest. Anything
 * with a build step injects the real one at build time and overrides this.
 */
#pragma once

namespace stoatworks::about
{
    inline constexpr auto name = "Delayline";
    inline constexpr auto slug = "delayline";
    inline constexpr auto hook = "Every pixel on its own delay line, for Resolume";
    inline constexpr auto licence = "MIT";
    inline constexpr auto guide = "";
    inline constexpr auto page = "https://stoatworks-labs.com/software/delayline/";
    inline constexpr auto repo = "https://github.com/stoatworks-labs/delayline";
    inline constexpr auto versionFallback = "v0.1.0";

    inline constexpr auto org = "Stoatworks Labs";
    inline constexpr auto home = "https://stoatworks-labs.com";
    inline constexpr auto tagline = "Open tools for the people who run the show.";

    /* The canonical funding links, matching FUNDING.yml and the support footer. */
    struct Link { const char* name; const char* url; };
    inline constexpr Link funding[] = {
        { "GitHub Sponsors", "https://github.com/sponsors/stoatworks-labs" },
        { "Ko-fi", "https://ko-fi.com/stoatworkslabs" },
        { "Patreon", "https://patreon.com/StoatworksLabs" },
        { "Liberapay", "https://liberapay.com/stoatworks-labs" },
    };
}
