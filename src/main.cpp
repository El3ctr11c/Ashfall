#include "ashfall/config.hpp"
#include "ashfall/renderer.hpp"
#include <GL/glew.h>
#include <GLFW/glfw3.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace ashfall;
struct Arguments {
    std::filesystem::path config="config/t420.cfg", save, screenshot;
    bool configRequired=false, noVsync=false;
    int frames=0;
    double benchmark=0;
};
Arguments arguments(int argc,char** argv) {
    Arguments args;
    for(int i=1;i<argc;++i) {
        const std::string key=argv[i];
        auto value=[&]() -> std::string {
            if(++i>=argc) throw std::runtime_error("Missing value for "+key);
            return argv[i];
        };
        if(key=="--config") {args.config=value(); args.configRequired=true;}
        else if(key=="--save") args.save=value();
        else if(key=="--screenshot") args.screenshot=value();
        else if(key=="--no-vsync") args.noVsync=true;
        else if(key=="--frames" || key=="--benchmark-seconds") {
            const auto number=value(); std::size_t consumed=0;
            const double parsed=std::stod(number,&consumed);
            if(consumed!=number.size() || !std::isfinite(parsed) || parsed<=0 || parsed>1'000'000)
                throw std::runtime_error("Invalid number for "+key);
            if(key=="--frames") {
                if(std::floor(parsed)!=parsed) throw std::runtime_error("Frame count must be an integer");
                args.frames=static_cast<int>(parsed);
            } else args.benchmark=parsed;
        }
        else throw std::runtime_error("Unknown argument: "+key+" (try --help)");
    }
    return args;
}
struct GlfwSession {
    GlfwSession() {
        glfwSetErrorCallback([](int code,const char* message){std::cerr<<"GLFW "<<code<<": "<<message<<'\n';});
        if(!glfwInit()) throw std::runtime_error("Cannot initialize GLFW. Run from a graphical desktop with working OpenGL drivers.");
    }
    ~GlfwSession() { glfwTerminate(); }
};
struct WindowDeleter {void operator()(GLFWwindow* w) const {glfwDestroyWindow(w);}};
using Window=std::unique_ptr<GLFWwindow,WindowDeleter>;
Window createWindow(const Config& config) {
    glfwDefaultWindowHints();
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR,3); glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR,3);
    glfwWindowHint(GLFW_OPENGL_PROFILE,GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_SAMPLES,0); glfwWindowHint(GLFW_DEPTH_BITS,16);
    GLFWwindow* result=glfwCreateWindow(config.width,config.height,"ASHFALL | First shelter",nullptr,nullptr);
    if(!result) {
        std::cerr<<"OpenGL 3.3 unavailable; trying the OpenGL 3.1 compatibility path.\n";
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR,1);
        glfwWindowHint(GLFW_OPENGL_PROFILE,GLFW_OPENGL_ANY_PROFILE);
        result=glfwCreateWindow(config.width,config.height,"ASHFALL | First shelter",nullptr,nullptr);
    }
    if(!result) throw std::runtime_error("OpenGL 3.1 or newer is required. Check glxinfo -B on Linux and install your GPU driver.");
    Window window(result);
    glfwMakeContextCurrent(window.get());
    glewExperimental=GL_TRUE;
    const GLenum error=glewInit();
    if(error!=GLEW_OK) throw std::runtime_error(std::string("OpenGL loader: ")+reinterpret_cast<const char*>(glewGetErrorString(error)));
    while(glGetError()!=GL_NO_ERROR) {} // GLEW may query legacy extensions in a core context.
    if(!GLEW_VERSION_3_1) throw std::runtime_error("The graphics driver does not expose OpenGL 3.1");
    std::cout<<"GPU: "<<glGetString(GL_RENDERER)<<"\nOpenGL: "<<glGetString(GL_VERSION)
             <<"\nGLSL: "<<glGetString(GL_SHADING_LANGUAGE_VERSION)<<'\n';
    glfwSetWindowSizeLimits(window.get(),640,360,GLFW_DONT_CARE,GLFW_DONT_CARE);
    return window;
}
struct Input {
    std::array<bool,GLFW_KEY_LAST+1> pressed{};
    double previousX{},previousY{},lookX{},lookY{},scroll{};
    bool firstMouse=true,captured=true,focusLost=false;
};
void bindInput(GLFWwindow* window,Input& input) {
    glfwSetWindowUserPointer(window,&input);
    glfwSetKeyCallback(window,[](GLFWwindow* w,int key,int,int action,int){
        if(key>=0 && key<=GLFW_KEY_LAST && action==GLFW_PRESS)
            static_cast<Input*>(glfwGetWindowUserPointer(w))->pressed[static_cast<std::size_t>(key)]=true;
    });
    glfwSetCursorPosCallback(window,[](GLFWwindow* w,double x,double y){
        auto& i=*static_cast<Input*>(glfwGetWindowUserPointer(w));
        if(!i.firstMouse && i.captured) {i.lookX+=x-i.previousX;i.lookY+=y-i.previousY;}
        i.previousX=x;i.previousY=y;i.firstMouse=false;
    });
    glfwSetScrollCallback(window,[](GLFWwindow* w,double,double y){
        static_cast<Input*>(glfwGetWindowUserPointer(w))->scroll+=y;
    });
    glfwSetWindowFocusCallback(window,[](GLFWwindow* w,int focused){
        if(!focused) static_cast<Input*>(glfwGetWindowUserPointer(w))->focusLost=true;
    });
    glfwSetInputMode(window,GLFW_CURSOR,GLFW_CURSOR_DISABLED);
    if(glfwRawMouseMotionSupported()) glfwSetInputMode(window,GLFW_RAW_MOUSE_MOTION,GLFW_TRUE);
}
void capture(GLFWwindow* window,Input& input,bool enabled) {
    input.captured=enabled;input.firstMouse=true;input.lookX=0;input.lookY=0;
    glfwSetInputMode(window,GLFW_CURSOR,enabled?GLFW_CURSOR_DISABLED:GLFW_CURSOR_NORMAL);
}
struct Session {
    SaveStore store;
    std::unique_ptr<World> world;
    Player player{PlayerState{}};
    explicit Session(const Config& config):store(config.savePath,config.seed) {reload(config);}
    void reload(const Config& config) {
        auto saved=store.loadPlayer();
        auto nextWorld=std::make_unique<World>(store,config.viewRadius,config.workers);
        PlayerState state=saved.value_or(PlayerState{});
        if(!saved) {state.x=8.5;state.z=8.5;state.yaw=-42;state.pitch=-10;}
        nextWorld->loadSpawn(state.x,state.z);
        auto obstructed=[&](double feet) {
            const int x=static_cast<int>(std::floor(state.x)),z=static_cast<int>(std::floor(state.z));
            for(int y=static_cast<int>(std::floor(feet));y<=static_cast<int>(std::floor(feet+Player::Height-0.001));++y)
                if(info(nextWorld->block(x,y,z)).solid) return true;
            return false;
        };
        if(!saved || obstructed(state.y)) {
            const int x=static_cast<int>(std::floor(state.x)),z=static_cast<int>(std::floor(state.z));
            int y=WorldHeight-1;
            while(y>0&&!info(nextWorld->block(x,y,z)).solid) --y;
            state.y=y+1.01;
        }
        world=std::move(nextWorld);player=Player(state);
    }
};
void screenshot(const std::filesystem::path& path,int width,int height) {
    std::vector<unsigned char> data(static_cast<std::size_t>(width)*height*3);
    glReadBuffer(GL_BACK);glPixelStorei(GL_PACK_ALIGNMENT,1);
    glReadPixels(0,0,width,height,GL_RGB,GL_UNSIGNED_BYTE,data.data());
    std::ofstream file(path,std::ios::binary);
    if(!file) throw std::runtime_error("Cannot write screenshot: "+path.string());
    file<<"P6\n"<<width<<' '<<height<<"\n255\n";
    for(int y=height-1;y>=0;--y)
        file.write(reinterpret_cast<const char*>(data.data()+static_cast<std::size_t>(y)*width*3),width*3);
    if(!file) throw std::runtime_error("Failed writing screenshot");
}
int run(const Arguments& args) {
    Config config=Config::load(args.config,args.configRequired);
    if(!args.save.empty()) config.savePath=args.save;
    if(args.noVsync || args.benchmark>0) config.vsync=false;
    GlfwSession glfw;
    Window window=createWindow(config);
    glfwSwapInterval(config.vsync?1:0);
    Input input;bindInput(window.get(),input);
    Renderer renderer;
    Session session(config);
    std::cout<<"World seed "<<session.store.seed()<<", save "<<config.savePath
             <<", radius "<<config.viewRadius<<", workers "<<config.workers<<'\n';
    HudState hud;hud.radius=config.viewRadius;
    hud.message="FIRST SHELTER: MINE TIMBER. CRAFT PLANKS. BUILD.";
    double messageUntil=glfwGetTime()+9;
    double previous=glfwGetTime(),start=previous,autosaveAt=previous+config.autosaveSeconds;
    double accumulator=0,placeCooldown=0,frameAverage=1.0/60.0,titleAt=previous;
    int frames=0;
    std::vector<double> benchmarkTimes;
    benchmarkTimes.reserve(10'000);
    auto message=[&](const std::string& text){if(!text.empty()){hud.message=text;messageUntil=glfwGetTime()+4;}};
    auto save=[&]() {
        try {session.world->save(session.player.state());message("WORLD AND INVENTORY SAVED");return true;}
        catch(const std::exception& e){std::cerr<<"Save failed: "<<e.what()<<'\n';message("SAVE FAILED - CHECK TERMINAL / DISK SPACE");return false;}
    };
    auto held=[&](int key){return glfwGetKey(window.get(),key)==GLFW_PRESS;};
    auto pressed=[&](int key){return input.pressed[static_cast<std::size_t>(key)];};
    bool cleanExit=false;
    while(!glfwWindowShouldClose(window.get())) {
        const double now=glfwGetTime(),rawDt=now-previous;
        previous=now;
        const double dt=std::min(rawDt,0.1);
        frameAverage=frameAverage*0.95+rawDt*0.05;
        input.pressed.fill(false);glfwPollEvents();
        if(pressed(GLFW_KEY_ESCAPE)||input.focusLost) {
            const bool enable=input.focusLost?false:!input.captured;
            input.focusLost=false;capture(window.get(),input,enable);
        }
        bool resumed=false;
        if(!input.captured && glfwGetMouseButton(window.get(),GLFW_MOUSE_BUTTON_LEFT)==GLFW_PRESS && glfwGetWindowAttrib(window.get(),GLFW_FOCUSED)) {
            capture(window.get(),input,true);resumed=true;
        }
        hud.paused=!input.captured;
        if(pressed(GLFW_KEY_F1)) hud.help=!hud.help;
        if(pressed(GLFW_KEY_F3)) hud.debug=!hud.debug;
        if(pressed(GLFW_KEY_F5)) {save();autosaveAt=now+config.autosaveSeconds;}
        if(pressed(GLFW_KEY_F9)) {
            try {
                session.reload(config);
                renderer.sync({},{});accumulator=0;
                message("LAST SAVED CHECKPOINT RESTORED");autosaveAt=now+config.autosaveSeconds;
            } catch(const std::exception& e) {std::cerr<<"Reload failed: "<<e.what()<<'\n';message("RELOAD FAILED - CHECK TERMINAL");}
        }
        if(hud.paused && pressed(GLFW_KEY_Q) && save()) {cleanExit=true;break;}
        if(input.captured) {
            session.player.look(input.lookX,input.lookY,config.sensitivity);
            for(int i=0;i<9;++i) if(pressed(GLFW_KEY_1+i)) session.player.state().selected=i;
            if(input.scroll!=0) {
                const int step=input.scroll>0?-1:1;
                session.player.state().selected=(session.player.state().selected+step+9)%9;
            }
            if(pressed(GLFW_KEY_R)) message(session.player.craftPlanks());
            if(pressed(GLFW_KEY_G)) message(session.player.craftGlass());
        }
        input.lookX=0;input.lookY=0;input.scroll=0;
        session.world->update(session.player.state().x,session.player.state().z);
        if(!hud.paused) {
            MovementInput movement;
            movement.forward=static_cast<float>(held(GLFW_KEY_W))-static_cast<float>(held(GLFW_KEY_S));
            movement.right=static_cast<float>(held(GLFW_KEY_D))-static_cast<float>(held(GLFW_KEY_A));
            movement.jump=held(GLFW_KEY_SPACE);movement.sprint=held(GLFW_KEY_LEFT_SHIFT);
            if(args.benchmark>0) {movement={};session.player.look(dt*90,0,1.0);}
            accumulator+=dt;
            constexpr double tick=1.0/120.0;
            int steps=0;
            while(accumulator>=tick && steps<12) {
                session.player.step(*session.world,movement,tick);accumulator-=tick;++steps;
            }
            if(steps==12) accumulator=std::min(accumulator,tick);
            auto& day=session.player.state().dayTime;
            day=std::fmod(day+dt/config.dayLengthSeconds,1.0);
            hud.target=raycast(*session.world,session.player.eye(),session.player.direction());
            const bool mining=!resumed && glfwGetMouseButton(window.get(),GLFW_MOUSE_BUTTON_LEFT)==GLFW_PRESS;
            message(session.player.mine(*session.world,hud.target,mining,dt));
            placeCooldown=std::max(0.0,placeCooldown-dt);
            if(glfwGetMouseButton(window.get(),GLFW_MOUSE_BUTTON_RIGHT)==GLFW_PRESS && placeCooldown<=0) {
                message(session.player.place(*session.world,hud.target));placeCooldown=0.20;
            }
        } else {
            accumulator=0;session.player.mine(*session.world,std::nullopt,false,0);
        }
        if(now>=autosaveAt && args.benchmark<=0) {save();autosaveAt=now+config.autosaveSeconds;}
        if(now>messageUntil) hud.message.clear();
        hud.world=session.world->stats();hud.fps=1.0/std::max(frameAverage,0.000001);hud.frameMs=frameAverage*1000;
        const auto resident=session.world->residentChunks();
        renderer.sync(session.world->takeMeshUpdates(),resident);
        int width=0,height=0;glfwGetFramebufferSize(window.get(),&width,&height);
        if(width==0||height==0) {glfwWaitEventsTimeout(0.1);previous=glfwGetTime();continue;}
        renderer.draw(session.player,width,height,{config.renderScale,config.colorLevels,config.dither},hud);
        ++frames;
        if(!args.screenshot.empty() && frames==(args.frames>0?args.frames:120)) screenshot(args.screenshot,width,height);
        glfwSwapBuffers(window.get());
        if(now-titleAt>1) {
            char title[180];
            std::snprintf(title,sizeof(title),"ASHFALL | %.0f FPS | %zu chunks | %zu triangles",hud.fps,hud.world.resident,renderer.stats().triangles);
            glfwSetWindowTitle(window.get(),title);titleAt=now;
        }
        if(args.benchmark>0 && now-start>3) benchmarkTimes.push_back(rawDt*1000);
        if((args.frames>0 && frames>=args.frames) || (args.benchmark>0 && now-start>=args.benchmark+3)) break;
    }
    if(args.benchmark>0 && !benchmarkTimes.empty()) {
        double total=0;for(double t:benchmarkTimes)total+=t;
        std::sort(benchmarkTimes.begin(),benchmarkTimes.end());
        const double mean=total/benchmarkTimes.size();
        std::cout<<"Rendered benchmark (3s warmup, vsync off): "<<1000.0/mean<<" FPS mean, "
                 <<mean<<" ms mean, "<<benchmarkTimes[static_cast<std::size_t>((benchmarkTimes.size()-1)*0.95)]
                 <<" ms p95; "<<benchmarkTimes.size()<<" frames.\n";
    }
    if(!cleanExit && args.benchmark<=0 && !save()) return 1;
    return 0;
}
}
int main(int argc,char** argv) {
    for(int i=1;i<argc;++i) if(std::string_view(argv[i])=="--help") {
        std::cout<<"ASHFALL - a persistent voxel first-shelter prototype\n"
                 <<"Usage: ashfall [--config FILE] [--save FILE] [--no-vsync]\n"
                 <<"               [--benchmark-seconds N] [--frames N] [--screenshot FILE.ppm]\n"
                 <<"WASD / mouse: move / look. Space: jump. Shift: sprint.\n"
                 <<"Hold left mouse: mine and collect. Right mouse: place. 1-9 / wheel: hotbar.\n"
                 <<"R: one log to four planks. G: two sand + ore to glass.\n"
                 <<"F1: guide. F3: stats. F5: save. F9: discard unsaved progress and reload.\n"
                 <<"Esc: pause / release mouse. Q while paused: save and quit.\n";
        return 0;
    }
    try {return run(arguments(argc,argv));}
    catch(const std::exception& e) {std::cerr<<"ASHFALL: "<<e.what()<<'\n';return 1;}
}
