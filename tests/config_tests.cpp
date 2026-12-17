#include "ashfall/config.hpp"
#include <chrono>
#include <fstream>
#include <stdexcept>
#include <string_view>
void testConfig() {
    const auto path=std::filesystem::temp_directory_path()/("ashfall-config-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".cfg");
    struct Cleanup {std::filesystem::path p;~Cleanup(){std::error_code e;std::filesystem::remove(p,e);}} cleanup{path};
    auto write=[&](std::string_view text){std::ofstream f(path);f<<text;};
    write("view_radius = 3\nworkers = 2\nvsync = false\nseed = 4294967295\ncolor_levels = 0\ndither = false\ncreatures = false\ncharacter = rn-miku\nthird_person = false\n");
    const auto valid=ashfall::Config::load(path,true);
    if(valid.viewRadius!=3||valid.workers!=2||valid.vsync||valid.colorLevels!=0||valid.dither||valid.creatures||valid.thirdPerson||valid.character!="rn-miku"||valid.seed!=4294967295U) throw std::runtime_error("Config values did not load");
    for(const auto text:{"workers = 0", "render_scale = nan", "color_levels = 1", "color_levels = 65", "dither = maybe", "view_radius = 2.5", "width = 1280oops", "unknown = 1", "seed = -1", "vsync = yes", "third_person = maybe", "character =", "workers=1\nworkers=2"}) {
        write(text);bool failed=false;
        try { (void)ashfall::Config::load(path,true); } catch(const std::exception&) {failed=true;}
        if(!failed) throw std::runtime_error(std::string("Config accepted invalid setting: ")+text);
    }
}
