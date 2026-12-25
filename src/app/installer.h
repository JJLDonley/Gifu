// installer.h - downloads KataGo, kata1 networks (one per chosen size) and the
// human SL network into <root>/katago (the layout the shipped engine profiles expect):
//
//   katago/<platform>-<backend>/katago[.exe] + cfgs     engine (release zip)
//   katago/<platform>-cuda/*.dll                        NVIDIA's libraries, for the CUDA build (Windows)
//   katago/networks/kata1-<family>-....bin.gz           networks
//   katago/networks/human/b18c384nbt-humanv0.bin.gz     human SL network
//
// Discovery is data-light: the newest GitHub release that has an asset for the
// chosen backend, and katagotraining.org's "strongest confidently-rated"
// network. Work runs on a background thread; the UI polls installer_state().
#pragma once

#include "base/str.h"
#include "platform/thread.h"

typedef struct KataGoBackend {
    const char *id;       // asset tag, e.g. "opencl", "eigenavx2", "cuda12.8-cudnn9.8.0"
    const char *dir;      // install folder suffix, e.g. "opencl" -> katago/<platform>-opencl
    const char *label;
    bool nvidia;          // the build needs NVIDIA's libraries beside it (katago_library_at)
} KataGoBackend;

// KataGo's CUDA download holds none of NVIDIA's libraries, and does not start without them. NVIDIA
// publishes them as archives anyone may download (developer.download.nvidia.com/compute/.../redist): the
// installer fetches these, checks each against NVIDIA's SHA-256 and puts the DLLs beside katago.exe, where
// Windows looks first. Nothing is installed on the system. The versions are the ones the build names.
typedef struct NvidiaLibrary {
    const char *label;     // e.g. "cuBLAS 12.8"
    const char *url;
    const char *sha256;    // of the archive, lowercase hex
    i64 size;              // of the archive, bytes
    const char *probe;     // one of its files in the engine's folder: there = installed
    const char *license;   // the name its licence text gets in the engine's folder
} NvidiaLibrary;
// The libraries `backend` needs on `os_name` ("windows" | "linux" | "macos"): none unless the installer can
// fetch them there (Windows, for now).
isize katago_library_count(const KataGoBackend *backend, StringView os_name);
const NvidiaLibrary *katago_library_at(isize index);
i64 katago_libraries_bytes(const KataGoBackend *backend, StringView os_name);   // the downloads, together
// Where an entry of such an archive goes in the engine's folder: its DLLs (by name) and its licence; false = left out.
bool katago_library_entry(const NvidiaLibrary *library, StringView entry, String *dest_name);

isize katago_backend_count(void);
const KataGoBackend *katago_backend_at(isize index);
const KataGoBackend *katago_backend_find(StringView id);

typedef struct DownloadAsset {
    String name;
    String url;
    String version;   // release tag
    i64 size;         // -1 if unknown
} DownloadAsset;
void download_asset_free(DownloadAsset *a);

// ---- Pure helpers (unit-tested) ------------------------------------------------------------
// From the GitHub releases API JSON (newest first): the first release with
// "katago-v<ver>-<backend>-<os>-x64.zip".
bool katago_pick_engine_asset(StringView releases_json, StringView backend, StringView os_name, DownloadAsset *out);
// The newest "*humanv*.bin.gz" release asset.
bool katago_pick_human_asset(StringView releases_json, DownloadAsset *out);
// From katagotraining.org/networks/: the strongest confidently-rated kata1 network name.
bool katago_strongest_network(StringView html, String *name);
// The highest-rated network of one architecture family (e.g. "b18c384nbt") with
// at least `min_games` rating games. Transformer nets (tf*) rate higher per
// visit but run an order of magnitude slower on OpenCL / CPU (13 vs 155
// visits/s on an Arc A770), so the installer asks for the fast convnet family.
bool katago_best_network(StringView html, StringView family, i64 min_games, String *name);
enum { KATAGO_NETWORK_MIN_GAMES = 1000 };
#define KATAGO_NETWORK_FAMILY "b18c384nbt"

// kata1 network families by size (blocks x channels), smallest first. Each can be
// downloaded (its best-rated network); the engine profiles pick one in Settings.
typedef struct NetworkFamily {
    const char *id;       // e.g. "b18c384nbt" (the file name's family part)
    const char *label;    // e.g. "18 blocks"
    const char *detail;   // speed / strength, size
} NetworkFamily;
isize katago_family_count(void);
const NetworkFamily *katago_family_at(isize index);
isize katago_family_find(StringView id);   // -1 if unknown
u32 katago_default_families(void);         // bit of KATAGO_NETWORK_FAMILY
String katago_network_url(StringView name);                       // the .bin.gz URL
String katago_network_url_in(StringView html, StringView name);   // as the networks page links it (.bin.gz or .txt.gz)

// ---- What is installed ---------------------------------------------------------------------
typedef struct InstallStatus {
    bool engine, network, human;   // network: any kata1 network
    bool libraries;                // NVIDIA's libraries are beside the engine, or the build needs none here
    u32 families;                  // bit i: a network of katago_family_at(i) is installed
} InstallStatus;
InstallStatus installer_detect(StringView katago_dir, const KataGoBackend *backend);

// ---- Background installer ------------------------------------------------------------------
typedef struct InstallRequest {
    String katago_dir;
    const KataGoBackend *backend;
    bool engine, human;
    u32 networks;   // bit i: download the best network of katago_family_at(i)
    bool libraries; // NVIDIA's libraries for the build (those not there yet)
} InstallRequest;

typedef struct InstallState {
    bool running, finished, failed;
    char label[192];   // what is happening now
    i64 done, total;   // bytes of the current download (total -1 = unknown)
    char error[256];
} InstallState;

typedef struct Installer {
    Thread thread;
    Mutex lock;
    InstallState state;   // guarded by lock
    InstallRequest request;
    volatile bool cancel;
    bool started;
} Installer;

void installer_start(Installer *in, StringView katago_dir, const KataGoBackend *backend, bool engine, bool libraries, u32 networks, bool human);

InstallState installer_state(Installer *in);
void installer_cancel(Installer *in);
void installer_finish(Installer *in);   // joins the thread (call once finished or after cancel)
