#include "eutherport_provision.h"
#include <OrbisRecompProvisioner/Provisioner.h>

#include <cstdio>
#include <string>

extern "C" bool eutherport_run_provisioner(const char *data_dir) {
    using namespace orbis_provisioner;
    GameManifest game;
    game.title = "Commander Keen 4";
    game.title_id = "CKEP01991";
    game.data_root = data_dir ? data_dir : "/data/CKeen4/EutherPort";
    game.presenter = "CKeen4 Recomp";
    game.display_hint = "Open the URL and select your Keen 4 folder or ZIP.";
    game.ingest_flags = IngestFlags::kExtractZip;

    for (const char *name : {
             "KEEN4E.EXE",
             "EGAGRAPH.CK4",
             "GAMEMAPS.CK4",
             "AUDIO.CK4",
             "IMPORT.OK",
         }) {
        game.required_files.push_back({name, 0, "", false});
    }

    FILE *f = std::fopen("/app0/installer.html", "rb");
    if (!f) {
        return false;
    }
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) {
        game.installer_html.append(buf, n);
    }
    std::fclose(f);

    return Provisioner_EnsureGameData(game);
}
