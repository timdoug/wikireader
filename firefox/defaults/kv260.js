// Preferences of the KV260 build, over those of Firefox.

// Telemetry, studies and experiments, and what the first start shows.
pref("datareporting.healthreport.uploadEnabled", false);
pref("datareporting.policy.dataSubmissionEnabled", false);
pref("toolkit.telemetry.enabled", false);
pref("toolkit.telemetry.unified", false);
pref("toolkit.telemetry.archive.enabled", false);
pref("telemetry.fog.init_on_shutdown", false);
pref("app.normandy.enabled", false);
pref("app.shield.optoutstudies.enabled", false);
pref("messaging-system.rsexperimentloader.enabled", false);
pref("browser.aboutwelcome.enabled", false);
pref("browser.startup.homepage_override.mstone", "ignore");
pref("browser.shell.checkDefaultBrowser", false);
pref("browser.warnOnQuitShortcut", false);
pref("browser.region.update.enabled", false);
pref("browser.region.network.url", "");
pref("browser.backup.enabled", false);
pref("browser.backup.scheduled.enabled", false);

// The new tab page loads stories and top sites; a blank page is quicker.
pref("browser.newtabpage.enabled", false);
pref("browser.startup.homepage", "about:blank");
pref("browser.newtab.preload", false);

// The feeds of the new tab page run in the parent process also when the page
// is off: top sites, stories, sponsored tiles and wallpapers, each with
// connections and signature checks at the start. The same holds for the
// messages about new features.
pref("browser.newtabpage.activity-stream.feeds.topsites", false);
pref("browser.newtabpage.activity-stream.feeds.system.topsites", false);
pref("browser.newtabpage.activity-stream.feeds.section.topstories", false);
pref("browser.newtabpage.activity-stream.feeds.system.topstories", false);
pref("browser.newtabpage.activity-stream.discoverystream.enabled", false);
pref("browser.newtabpage.activity-stream.showSponsored", false);
pref("browser.newtabpage.activity-stream.showSponsoredTopSites", false);
pref("browser.newtabpage.activity-stream.unifiedAds.tiles.enabled", false);
pref("browser.newtabpage.activity-stream.unifiedAds.spocs.enabled", false);
pref("browser.newtabpage.activity-stream.newtabWallpapers.enabled", false);
pref("browser.newtabpage.activity-stream.asrouter.providers.message-groups", "");
pref("browser.newtabpage.activity-stream.asrouter.providers.onboarding", "");
pref("browser.newtabpage.activity-stream.asrouter.providers.cfr", "");
pref("browser.newtabpage.activity-stream.asrouter.providers.messaging-experiments", "");

// These lists come from a Google service, with a key that this build is
// without.
pref("browser.safebrowsing.malware.enabled", false);
pref("browser.safebrowsing.phishing.enabled", false);
pref("browser.safebrowsing.downloads.enabled", false);
pref("browser.safebrowsing.blockedURIs.enabled", false);

// Connections in the background that a page does not depend on. Each one
// costs a TLS handshake at the start.
pref("network.captive-portal-service.enabled", false);
pref("network.connectivity-service.enabled", false);
pref("dom.push.connection.enabled", false);
pref("extensions.getAddons.cache.enabled", false);
pref("extensions.systemAddon.update.enabled", false);
pref("browser.search.update", false);
pref("browser.urlbar.quicksuggest.enabled", false);
pref("browser.urlbar.suggest.trending", false);
pref("media.gmp-manager.updateEnabled", false);
pref("network.trr.mode", 5);
pref("browser.discovery.enabled", false);
pref("browser.ml.enable", false);
pref("extensions.pocket.enabled", false);
pref("signon.management.page.breach-alerts.enabled", false);
pref("privacy.trackingprotection.enabled", false);

// Four processors: two processes for pages, and none started in advance.
pref("fission.autostart", false);
pref("dom.ipc.processCount", 2);
pref("dom.ipc.processPrelaunch.enabled", false);
pref("browser.tabs.remote.separatePrivilegedContentProcess", false);
pref("network.process.enabled", false);
pref("media.rdd-process.enabled", false);
pref("media.utility-process.enabled", false);

// Fewer frames to draw in software.
pref("ui.prefersReducedMotion", 1);
pref("general.smoothScroll", false);
