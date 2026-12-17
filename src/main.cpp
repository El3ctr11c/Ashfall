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
#include <random>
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
// Game files are found from any starting folder: here, beside the program, or above its
// build folder. Saves are different and always stay relative to the starting folder.
std::filesystem::path locate(const std::filesystem::path& file,const char* program) {
    std::error_code error;
    if(std::filesystem::exists(file,error)) return file;
    auto self=std::filesystem::canonical("/proc/self/exe",error);
    if(error) self=std::filesystem::absolute(program,error);
    for(const auto& folder:{self.parent_path(),self.parent_path().parent_path()})
        if(std::filesystem::exists(folder/file,error)) return folder/file;
    return file;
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
    GLFWwindow* result=glfwCreateWindow(config.width,config.height,"ASHFALL",nullptr,nullptr);
    if(!result) {
        std::cerr<<"OpenGL 3.3 unavailable; trying the OpenGL 3.1 compatibility path.\n";
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR,1);
        glfwWindowHint(GLFW_OPENGL_PROFILE,GLFW_OPENGL_ANY_PROFILE);
        result=glfwCreateWindow(config.width,config.height,"ASHFALL",nullptr,nullptr);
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
    Creatures creatures;
    Arsenal arsenal{std::random_device{}()};
    static constexpr double SpawnX=8.5,SpawnZ=8.5;
    explicit Session(const Config& config):store(config.savePath,config.seed),creatures(std::random_device{}(),config.creatures) {reload(config);}
    static double groundAt(const World& world,double x,double z) {
        const auto ground=raycast(world,{x,WorldHeight-2.0,z},{0,-1,0},WorldHeight);
        return (ground?ground->position.y:WorldHeight*0.5)+0.05;
    }
    void respawn() {
        glm::dvec3 place(SpawnX,0,SpawnZ);
        const auto& beacons=player.state().beacons;
        if(!beacons.empty()) place=beacons.back()+glm::dvec3(0.8,0.3,0);
        world->loadSpawn(place.x,place.z);
        if(beacons.empty() || world->solid(place+glm::dvec3(0,0.9,0))) place.y=groundAt(*world,place.x,place.z);
        player.respawn(place);
        creatures.clear();
    }
    void reload(const Config& config) {
        auto saved=store.loadPlayer();
        auto nextWorld=std::make_unique<World>(store,config.viewRadius,config.workers);
        PlayerState state=saved.value_or(PlayerState{});
        if(!saved) {
            state.x=SpawnX;state.z=SpawnZ;state.yaw=-42;state.pitch=-10;
            state.inventory[static_cast<std::size_t>(Item::Revolver)]=1.0;
        }
        nextWorld->loadSpawn(state.x,state.z);
        const bool buried=saved && nextWorld->solid({state.x,state.y+0.9,state.z});
        if(!saved || buried) state.y=groundAt(*nextWorld,state.x,state.z);
        world=std::move(nextWorld);player=Player(state);creatures.clear();arsenal=Arsenal(std::random_device{}());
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
int run(const Arguments& args,const char* program) {
    Config config=Config::load(args.configRequired?args.config:locate(args.config,program),args.configRequired);
    if(!args.save.empty()) config.savePath=args.save;
    if(args.noVsync || args.benchmark>0) config.vsync=false;
    GlfwSession glfw;
    Window window=createWindow(config);
    glfwSwapInterval(config.vsync?1:0);
    Input input;bindInput(window.get(),input);
    Session session(config);
    Renderer renderer(session.world->terrain());
    // A broken or missing model never stops the game; it falls back to first person.
    const auto characters=findCharacters(locate("assets/characters",program));
    std::optional<CharacterModel> model;
    CharacterAnimator animator;
    ChaseCamera camera;
    CharacterView view;
    std::size_t chosen=0;
    enum class View {Far, Near, FirstPerson};
    View perspective=config.thirdPerson?View::Far:View::FirstPerson;
    const auto wear=[&](std::size_t index) {
        try {
            model=CharacterModel::load(characters[index]);
            renderer.setCharacter(*model);
            chosen=index;
            return true;
        } catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return false;}
    };
    for(std::size_t i=0;i<characters.size();++i) if(characters[i].stem()==config.character) wear(i);
    for(std::size_t i=0;i<characters.size() && !model;++i) wear(i);
    if(!model) std::cout<<"No character models in assets/characters; playing in first person. See README.md.\n";
    std::cout<<"World seed "<<session.store.seed()<<", save "<<config.savePath
             <<", radius "<<config.viewRadius<<", workers "<<config.workers<<'\n';
    HudState hud;hud.radius=config.viewRadius;
    if(model) { // an optional line kept beside local models, shown on the pause screen
        std::ifstream note(locate("assets/characters",program)/"credit.txt");
        std::getline(note,hud.credit);
        if(hud.credit.size()>60) hud.credit.resize(60);
    }
    hud.message="SOMEONE LIVED HERE ONCE. SEARCH WHAT THEY LEFT.";
    double messageUntil=glfwGetTime()+9;
    double previous=glfwGetTime(),start=previous,autosaveAt=previous+config.autosaveSeconds;
    double accumulator=0,strikeCooldown=0,frameAverage=1.0/60.0,titleAt=previous;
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
    const auto openBag=[&](bool open) {
        hud.inventory=open;
        capture(window.get(),input,!open);
    };
    const auto propName=[](PropKind kind) -> std::string {
        switch(kind) {
        case PropKind::Crystal: return "CRYSTALS";
        case PropKind::ScrapHeap: return "SCRAP HEAP";
        case PropKind::Machine: return "DEAD MACHINE";
        default: return "WRECK";
        }
    };
    const auto owned=[&](int index) {
        const auto tool=static_cast<Tool>(index);
        return !isGun(tool) || session.player.amount(gunItem(tool))>=1.0;
    };
    int lastTool=0,lastGun=BuildToolCount; // what Q goes back to
    bool cleanExit=false,mouseWasDown=false,rightWasDown=false,clickHeld=false,safety=false;
    while(!glfwWindowShouldClose(window.get())) {
        const double now=glfwGetTime(),rawDt=now-previous;
        previous=now;
        const double dt=std::min(rawDt,0.1);
        frameAverage=frameAverage*0.95+rawDt*0.05;
        input.pressed.fill(false);glfwPollEvents();
        if(input.focusLost) hud.inventory=false;
        if(hud.inventory && (pressed(GLFW_KEY_ESCAPE)||pressed(GLFW_KEY_TAB)||pressed(GLFW_KEY_I))) openBag(false);
        else if(input.captured && !session.player.dead() && (pressed(GLFW_KEY_TAB)||pressed(GLFW_KEY_I))) openBag(true);
        else if(pressed(GLFW_KEY_ESCAPE)||input.focusLost) {
            const bool enable=input.focusLost?false:!input.captured;
            input.focusLost=false;capture(window.get(),input,enable);
        }
        bool resumed=false;
        const bool clicked=glfwGetMouseButton(window.get(),GLFW_MOUSE_BUTTON_LEFT)==GLFW_PRESS;
        if(!input.captured && !hud.inventory && glfwGetMouseButton(window.get(),GLFW_MOUSE_BUTTON_LEFT)==GLFW_PRESS && glfwGetWindowAttrib(window.get(),GLFW_FOCUSED)) {
            capture(window.get(),input,true);resumed=true;
        }
        hud.paused=!input.captured && !hud.inventory;
        if(hud.inventory) {
            int windowWidth=0,windowHeight=0,pixelWidth=0,pixelHeight=0;
            glfwGetWindowSize(window.get(),&windowWidth,&windowHeight);glfwGetFramebufferSize(window.get(),&pixelWidth,&pixelHeight);
            double cursorX=0,cursorY=0;glfwGetCursorPos(window.get(),&cursorX,&cursorY);
            hud.cursor={cursorX*pixelWidth/std::max(1,windowWidth),cursorY*pixelHeight/std::max(1,windowHeight)};
            const InventoryLayout layout{pixelWidth,pixelHeight};
            if(pressed(GLFW_KEY_Q)) hud.page=1-hud.page;
            if(clicked && !clickHeld) for(int page=0;page<2;++page) if(layout.tab(static_cast<std::size_t>(page)).contains(hud.cursor)) hud.page=page;
            for(std::size_t i=0;i<InventoryLayout::rows(hud.page);++i)
                if(pressed(GLFW_KEY_1+static_cast<int>(i)) || (clicked && !clickHeld && layout.recipe(i).contains(hud.cursor)))
                    message(session.player.craft(Recipes[InventoryLayout::first(hud.page)+i]));
            mouseWasDown=rightWasDown=true; // closing the screen must not also dig
        }
        clickHeld=clicked;
        const bool frozen=hud.paused || hud.inventory;
        if(pressed(GLFW_KEY_F1)) hud.help=!hud.help;
        if(pressed(GLFW_KEY_F3)) hud.debug=!hud.debug;
        if(pressed(GLFW_KEY_V)) {
            if(model) perspective=static_cast<View>((static_cast<int>(perspective)+1)%3);
            else message("NO CHARACTER MODELS - SEE README");
        }
        if(pressed(GLFW_KEY_C) && characters.size()>1) {
            const bool changed=wear((chosen+1)%characters.size());
            message(changed?"CHARACTER: "+model->name:"THAT CHARACTER COULD NOT BE LOADED");
        }
        if(pressed(GLFW_KEY_F5)) {save();autosaveAt=now+config.autosaveSeconds;}
        if(pressed(GLFW_KEY_F9)) {
            try {
                session.reload(config);
                renderer.sync({},{});accumulator=0;
                message("LAST SAVED CHECKPOINT RESTORED");autosaveAt=now+config.autosaveSeconds;
            } catch(const std::exception& e) {std::cerr<<"Reload failed: "<<e.what()<<'\n';message("RELOAD FAILED - CHECK TERMINAL");}
        }
        if(hud.paused && pressed(GLFW_KEY_Q) && save()) {cleanExit=true;break;}
        if(input.captured && session.player.dead()) {
            if(pressed(GLFW_KEY_SPACE)) {session.respawn();accumulator=0;message("YOU RISE AGAIN");}
        } else if(input.captured) {
            session.player.look(input.lookX,input.lookY,config.sensitivity/hud.zoom);
            auto& selected=session.player.state().selected;
            if(pressed(GLFW_KEY_Q)) {
                const bool armed=isGun(static_cast<Tool>(selected));
                (armed?lastGun:lastTool)=selected;
                selected=armed?lastTool:lastGun;
                if(!owned(selected)) selected=BuildToolCount;
            }
            const int group=isGun(static_cast<Tool>(selected))?BuildToolCount:0; // keys and wheel stay within tools or guns
            for(int i=0;i<BuildToolCount;++i) if(pressed(GLFW_KEY_1+i)) {
                if(owned(group+i)) selected=group+i;
                else message("NOT BUILT YET - PRESS TAB, THEN Q FOR GUNS");
            }
            if(input.scroll!=0) {
                const int step=input.scroll>0?BuildToolCount-1:1;
                int next=selected-group;
                do next=(next+step)%BuildToolCount; while(next!=selected-group && !owned(group+next));
                selected=group+next;
            }
            if(pressed(GLFW_KEY_LEFT_BRACKET)) session.player.resizeBrush(-0.4);
            if(pressed(GLFW_KEY_RIGHT_BRACKET)) session.player.resizeBrush(0.4);
            if(pressed(GLFW_KEY_R)) message(session.player.craft(Item::Beacon));
            if(pressed(GLFW_KEY_G)) message(session.player.craft(Item::Charge));
        }
        input.lookX=0;input.lookY=0;input.scroll=0;
        session.world->update(session.player.state().x,session.player.state().z);
        if(!frozen) {
            MovementInput movement;
            movement.forward=static_cast<float>(held(GLFW_KEY_W))-static_cast<float>(held(GLFW_KEY_S));
            movement.right=static_cast<float>(held(GLFW_KEY_D))-static_cast<float>(held(GLFW_KEY_A));
            movement.jump=held(GLFW_KEY_SPACE);movement.sprint=held(GLFW_KEY_LEFT_SHIFT);
            if(args.benchmark>0) {movement={};session.player.look(dt*90,0,1.0);}
            const bool alive=!session.player.dead();
            const auto tool=static_cast<Tool>(session.player.state().selected);
            const bool armed=isGun(tool);
            const bool ready=!resumed && alive;
            const bool mouseDown=glfwGetMouseButton(window.get(),GLFW_MOUSE_BUTTON_LEFT)==GLFW_PRESS;
            const bool rightDown=glfwGetMouseButton(window.get(),GLFW_MOUSE_BUTTON_RIGHT)==GLFW_PRESS;
            safety=(safety || resumed) && mouseDown; // the click that resumes must not also fire
            session.arsenal.step(dt);
            session.creatures.holdRockets(ready && rightDown && tool==Tool::Launcher);
            accumulator+=dt;
            constexpr double tick=1.0/120.0;
            int steps=0;
            while(accumulator>=tick && steps<12) {
                if(!session.player.dead()) session.player.step(*session.world,movement,tick);
                session.creatures.step(*session.world,session.player,tick);
                accumulator-=tick;++steps;
            }
            if(steps==12) accumulator=std::min(accumulator,tick);
            auto& day=session.player.state().dayTime;
            day=std::fmod(day+dt/config.dayLengthSeconds,1.0);
            message(session.creatures.news());
            if(alive && session.player.dead()) message("KILLED");
            hud.target=armed?std::nullopt:raycast(*session.world,session.player.eye(),session.player.direction(),Player::Reach);
            const auto enemy=session.creatures.aim(*session.world,session.player,Creatures::GunReach);
            hud.enemy={};
            if(enemy) {
                const auto& creature=session.creatures.creatures()[enemy->index];
                hud.enemy=info(creature.kind).name;
                hud.enemyHealth=static_cast<float>(creature.health/info(creature.kind).health);
            }
            strikeCooldown=std::max(0.0,strikeCooldown-dt);
            const bool inReach=enemy && enemy->distance<=Creatures::StrikeReach;
            // F always punches; the left button does too unless it fires a gun.
            const bool punching=pressed(GLFW_KEY_F) || (!armed && mouseDown && !mouseWasDown);
            if(punching && !resumed && session.creatures.parry(session.player)) {
                message("PARRIED");strikeCooldown=0.35;
            } else if((punching || (!armed && mouseDown)) && !resumed && inReach && strikeCooldown<=0) {
                message(session.creatures.strike(*session.world,session.player));strikeCooldown=0.35;
            }
            const bool previousMouse=mouseWasDown;
            mouseWasDown=mouseDown;
            const bool pressedMouse=mouseDown && !previousMouse;
            if(pressedMouse && !armed && !resumed && !inReach) message(session.player.takeBeacon(*session.world));
            // A strike that just landed should not also dig into the ground behind it.
            const bool digging=mouseDown && !armed && ready && !inReach && strikeCooldown<=0;
            const bool rightPressed=rightDown && !rightWasDown;
            rightWasDown=rightDown;
            if(armed && ready && mouseDown && !safety) message(session.arsenal.fire(*session.world,session.player,session.creatures,tool));
            if(armed && ready && rightPressed) message(session.arsenal.fireOther(*session.world,session.player,session.creatures,tool));
            if(armed) message(session.creatures.news());
            const bool shaping=rightDown && ready && !digging && (tool==Tool::Raise || tool==Tool::Flatten);
            if(digging || shaping) {
                const auto mode=digging?SculptMode::Dig:(tool==Tool::Raise?SculptMode::Raise:SculptMode::Flatten);
                if(shaping && tool==Tool::Raise && session.player.amount(Item::Soil)<0.5) message("NO SOIL - DIG FIRST");
                const auto result=session.player.sculpt(*session.world,mode,hud.target,dt);
                session.creatures.debris(result);
                message(session.player.collect(result));
                if(result.changed && hud.target) {
                    const auto& rgb=info(hud.target->material).color;
                    session.creatures.burst(hud.target->position+hud.target->normal*0.2,glm::vec3(rgb[0],rgb[1],rgb[2])/255.0F,3,3.0);
                }
            }
            if(!shaping) session.player.releaseTool();
            hud.working=(digging || shaping) && hud.target.has_value();
            if(rightPressed && ready && tool==Tool::Beacon) message(session.player.placeBeacon(hud.target));
            if(rightPressed && ready && tool==Tool::Charge) message(session.creatures.throwCharge(session.player));
            if(rightPressed && ready && tool==Tool::Medkit) message(session.player.useMedkit());
            const auto find=ready?session.world->find(session.player.feet(),session.player.direction(),2.8):std::nullopt;
            hud.prompt=find?"E  SEARCH "+propName(find->kind):std::string();
            if(find && pressed(GLFW_KEY_E)) {
                const auto result=session.world->take(*find);
                session.creatures.debris(result);
                message(session.player.collect(result));
            }
            for(int i=0;i<GunCount;++i) hud.ready[static_cast<std::size_t>(i)]=session.arsenal.ready(static_cast<Tool>(BuildToolCount+i));
            hud.coins=session.arsenal.coins();hud.recoil=session.arsenal.recoil();hud.flash=session.arsenal.flashing();
            const float zoom=ready && rightDown && tool==Tool::Railgun?3.0F:1.0F;
            hud.zoom+=(zoom-hud.zoom)*static_cast<float>(1.0-std::exp(-16.0*dt));
            session.player.settleBeacons(*session.world,dt);
            hud.brush=session.player.brush();hud.time=now;
        } else {
            accumulator=0;hud.working=false;session.player.releaseTool();
        }
        if(now>=autosaveAt && args.benchmark<=0) {save();autosaveAt=now+config.autosaveSeconds;}
        if(now>messageUntil) hud.message.clear();
        hud.world=session.world->stats();hud.fps=1.0/std::max(frameAverage,0.000001);hud.frameMs=frameAverage*1000;
        const auto resident=session.world->residentChunks();
        renderer.sync(session.world->takeMeshUpdates(),resident);
        int width=0,height=0;glfwGetFramebufferSize(window.get(),&width,&height);
        if(width==0||height==0) {glfwWaitEventsTimeout(0.1);previous=glfwGetTime();continue;}
        const bool outside=perspective!=View::FirstPerson && model.has_value();
        if(outside) {
            const double step=frozen?0.0:dt;
            const auto button=[&](int which){return glfwGetMouseButton(window.get(),which)==GLFW_PRESS;};
            const bool acting=!frozen && !resumed && (button(GLFW_MOUSE_BUTTON_LEFT) || button(GLFW_MOUSE_BUTTON_RIGHT) || held(GLFW_KEY_F));
            animator.update(session.player,hud.working,acting,step);
            camera.update(*session.world,session.player,animator.engaged(),step,perspective==View::Near?ChaseCamera::Near:ChaseCamera::Far);
            view.camera=camera.position();view.aim=camera.aim();view.visible=!camera.crowded();
            view.pose=animator.pose(*model);
            view.exposure+=(static_cast<float>(session.world->exposure(session.player.eye()))-view.exposure)*static_cast<float>(1.0-std::exp(-8.0*step));
        }
        renderer.draw(session.player,width,height,{config.renderScale,config.colorLevels,config.dither},hud,&session.creatures,outside?&view:nullptr);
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
        std::cout<<"ASHFALL - a persistent, fully diggable survival world\n"
                 <<"Usage: ashfall [--config FILE] [--save FILE] [--no-vsync]\n"
                 <<"               [--benchmark-seconds N] [--frames N] [--screenshot FILE.ppm]\n"
                 <<"WASD / mouse: move / look. Space: jump. Shift: sprint.\n"
                 <<"Q: switch between tools and guns. 1-5 or wheel: pick one.\n"
                 <<"With a tool, hold left mouse to dig. Right mouse uses the tool:\n"
                 <<"  raise ground, flatten, place beacon, throw charge, medkit. [ and ]: brush size.\n"
                 <<"With a gun, left mouse fires. Right mouse is its second trick:\n"
                 <<"  revolver coin, shotgun explosive, nailgun burst, railgun zoom, rocket hold.\n"
                 <<"Left mouse with a tool also strikes creatures, parries shots, and packs up beacons.\n"
                 <<"E: search wrecks and machines. Tab: inventory and workbench.\n"
                 <<"F: punch, or parry a close fireball. R: build beacon. G: build charge.\n"
                 <<"V: far, close, or first-person view. C: change character.\n"
                 <<"F1: guide. F3: stats. F5: save. F9: discard unsaved progress and reload.\n"
                 <<"Esc: pause / release mouse. Q while paused: save and quit.\n";
        return 0;
    }
    try {return run(arguments(argc,argv),argv[0]);}
    catch(const std::exception& e) {std::cerr<<"ASHFALL: "<<e.what()<<'\n';return 1;}
}
