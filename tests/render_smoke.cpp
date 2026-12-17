#include "ashfall/renderer.hpp"
#include <GL/glew.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <unordered_set>
#include <vector>

namespace {
struct Context {
    EGLDisplay display=EGL_NO_DISPLAY;
    EGLSurface surface=EGL_NO_SURFACE;
    EGLContext context=EGL_NO_CONTEXT;
    ~Context() {
        if(display!=EGL_NO_DISPLAY) {
            eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
            if(context!=EGL_NO_CONTEXT) eglDestroyContext(display,context);
            if(surface!=EGL_NO_SURFACE) eglDestroySurface(display,surface);
            eglTerminate(display);
        }
    }
    void initialize(int width,int height) {
        display=eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA,EGL_DEFAULT_DISPLAY,nullptr);
        if(display==EGL_NO_DISPLAY || !eglInitialize(display,nullptr,nullptr)) throw std::runtime_error("No surfaceless EGL implementation");
        if(!eglBindAPI(EGL_OPENGL_API)) throw std::runtime_error("EGL cannot bind desktop OpenGL");
        const EGLint configAttributes[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_BIT,
            EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_NONE};
        EGLConfig config{};EGLint count=0;
        if(!eglChooseConfig(display,configAttributes,&config,1,&count)||count!=1) throw std::runtime_error("No EGL pbuffer config");
        const EGLint surfaceAttributes[]={EGL_WIDTH,width,EGL_HEIGHT,height,EGL_NONE};
        surface=eglCreatePbufferSurface(display,config,surfaceAttributes);
        if(surface==EGL_NO_SURFACE) throw std::runtime_error("Cannot create EGL pbuffer");
        const EGLint attributes[]={EGL_CONTEXT_MAJOR_VERSION,3,EGL_CONTEXT_MINOR_VERSION,3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};
        context=eglCreateContext(display,config,EGL_NO_CONTEXT,attributes);
        if(context==EGL_NO_CONTEXT) {
            const EGLint fallback[]={EGL_CONTEXT_MAJOR_VERSION,3,EGL_CONTEXT_MINOR_VERSION,1,EGL_NONE};
            context=eglCreateContext(display,config,EGL_NO_CONTEXT,fallback);
        }
        if(context==EGL_NO_CONTEXT || !eglMakeCurrent(display,surface,surface,context)) throw std::runtime_error("Cannot activate OpenGL context");
        glewExperimental=GL_TRUE;
        const auto result=glewInit();
        // GLEW's GLX build reports no X display after initializing GL entry points.
        if(result!=GLEW_OK && result!=GLEW_ERROR_NO_GLX_DISPLAY) throw std::runtime_error("GLEW initialization failed");
        while(glGetError()!=GL_NO_ERROR) {}
        if(!GLEW_VERSION_3_1) throw std::runtime_error("Need OpenGL 3.1+");
    }
};
}
int main(int argc,char** argv) {
    using namespace ashfall;
    try {
        constexpr int width=960,height=540;
        Context context;context.initialize(width,height);
        std::cout<<"Renderer: "<<glGetString(GL_RENDERER)<<" | "<<glGetString(GL_VERSION)<<'\n';
        Terrain terrain(420);
        Renderer renderer(terrain);
        std::vector<MeshUpdate> updates;
        std::vector<ChunkPos> resident;
        for(int z=-4;z<=4;++z) for(int x=-4;x<=4;++x) {
            ChunkPos p{x,z};const auto data=terrain.generate(p);
            resident.push_back(p);updates.push_back({p,buildMesh(data),terrain.props(p,data)});
        }
        renderer.sync(std::move(updates),resident);
        PlayerState state;state.x=8.5;state.z=8.5;state.y=terrain.height(8.5,8.5)+0.1;state.yaw=-42;state.pitch=-12;
        state.inventory={120,7,4,1,2};
        state.beacons.push_back({10.5,terrain.height(10.5,4.5),4.5});
        Player player(state);
        HudState hud;hud.fps=60;hud.frameMs=16.7;hud.radius=4;hud.world.resident=81;
        hud.message="FIRST SHELTER / RENDER VALIDATION";
        Creatures creatures(3,false);
        const auto front=glm::dvec3(state.x,state.y,state.z);
        const auto facing=glm::normalize(glm::dvec3(player.direction().x,0,player.direction().z));
        const glm::dvec3 side(-facing.z,0,facing.x);
        for(const double offset:{-0.9,0.9}) {
            auto place=front+facing*3.5+side*offset;
            place.y=terrain.height(place.x,place.z);
            auto& husk=creatures.spawn(CreatureKind::Husk,place);
            husk.yaw=std::atan2(-facing.z,-facing.x)+offset*0.5;husk.stride=0.6+offset*0.5;
            if(offset>0) husk.windup=0.2;
        }
        auto& ember=creatures.spawn(CreatureKind::Ember,front+facing*5.0+side*3.0+glm::dvec3(0,1.8,0));
        ember.yaw=std::atan2(-facing.z,-facing.x);ember.windup=0.3;
        Projectile shot;shot.position=front+facing*3.0-side*2.2+glm::dvec3(0,1.6,0);shot.life=1.3;
        creatures.projectiles().push_back(shot);
        creatures.burst(front+facing*3.2+side*0.9+glm::dvec3(0,1.2,0),{0.62F,0.03F,0.03F},30,1.0);
        renderer.draw(player,width,height,{},hud);
        const auto emptyTriangles=renderer.stats().triangles;
        renderer.draw(player,width,height,{},hud,&creatures);
        if(renderer.stats().triangles<=emptyTriangles) throw std::runtime_error("Creatures were not submitted");
        glFinish();
        if(const auto error=glGetError();error!=GL_NO_ERROR) throw std::runtime_error("OpenGL error: "+std::to_string(error));
        const auto statistics=renderer.stats();
        if(statistics.drawCalls==0 || statistics.triangles<100) throw std::runtime_error("No terrain was submitted");
        std::vector<unsigned char> pixels(width*height*3);
        glPixelStorei(GL_PACK_ALIGNMENT,1);glReadPixels(0,0,width,height,GL_RGB,GL_UNSIGNED_BYTE,pixels.data());
        std::unordered_set<unsigned> colors;
        for(int y=180;y<350;++y) for(int x=340;x<800;++x) {
            const auto index=static_cast<std::size_t>(y*width+x)*3;
            colors.insert((static_cast<unsigned>(pixels[index])<<16U)|(static_cast<unsigned>(pixels[index+1])<<8U)|pixels[index+2]);
        }
        if(colors.size()<30) throw std::runtime_error("Scene is blank or lacks terrain detail");
        if(argc>1) {
            std::ofstream file(argv[1],std::ios::binary);
            file<<"P6\n"<<width<<' '<<height<<"\n255\n";
            for(int y=height-1;y>=0;--y) file.write(reinterpret_cast<const char*>(pixels.data()+y*width*3),width*3);
            if(!file) throw std::runtime_error("Could not write smoke screenshot");
        }
        // A character made of one triangle per bone, drawn from a camera behind the player.
        CharacterModel model;model.layers=1;
        model.pixels.assign(std::size_t{256}*256*4,255);
        for(std::size_t i=0;i<BoneCount;++i) {
            model.joints[i]=glm::vec3(0,0.1F*static_cast<float>(i),0.1F);
            for(int corner=0;corner<3;++corner) {
                CharacterVertex v{model.joints[i]+glm::vec3(0,corner==1?0.3F:0.0F,corner==2?0.3F:0.0F),glm::vec3(0.5F,0.5F,0),{static_cast<std::uint8_t>(i),0,0,0},{255,0,0,0}};
                model.indices.push_back(static_cast<std::uint16_t>(model.vertices.size()));model.vertices.push_back(v);
            }
        }
        renderer.setCharacter(model);renderer.setCharacter(model); // switching reuses the buffers
        CharacterAnimator animator;animator.update(player,true,true,0.016);
        CharacterView view;view.camera=player.eye()-player.direction()*3.0;view.aim=player.eye()+player.direction()*9.0;view.pose=animator.pose(model);
        view.visible=false;renderer.draw(player,width,height,{},hud,&creatures,&view);
        const auto hidden=renderer.stats().triangles;
        view.visible=true;renderer.draw(player,width,height,{},hud,&creatures,&view);
        if(renderer.stats().triangles<hidden+BoneCount) throw std::runtime_error("Character was not submitted");
        if(const auto error=glGetError();error!=GL_NO_ERROR) throw std::runtime_error("OpenGL character error: "+std::to_string(error));
        hud.inventory=true;hud.prompt="E  SEARCH WRECK";
        for(const auto& size:{glm::ivec2(width,height),glm::ivec2(640,360)}) {
            const InventoryLayout layout{size.x,size.y};const auto panel=layout.panel();
            hud.cursor={layout.recipe(0).x+5,layout.recipe(0).y+5};
            for(const auto& r:{layout.item(0),layout.item(CarriedCount-1),layout.recipe(InventoryLayout::rows(0)-1)})
                if(r.x<panel.x||r.y<panel.y||r.x+r.w>panel.x+panel.w||r.y+r.h>panel.y+panel.h-20||panel.x<0||panel.y<0) throw std::runtime_error("Inventory does not fit");
            for(hud.page=0;hud.page<2;++hud.page) renderer.draw(player,size.x,size.y,{},hud,&creatures);
        }
        hud.inventory=false;
        // Every gun in hand, with one of each shot and a beam in the air.
        creatures.projectiles().clear();
        for(const auto kind:{ShotKind::Parried,ShotKind::Charge,ShotKind::Rocket,ShotKind::Nail,ShotKind::Coin})
            creatures.projectiles().push_back({front+facing*4.0+glm::dvec3(0,1.5,0),facing*5.0+glm::dvec3(0,kind==ShotKind::Nail?50.0:0.0,0),1.0,kind});
        for(int i=BuildToolCount;i<ToolCount;++i) {
            player.state().selected=i;player.amount(gunItem(static_cast<Tool>(i)))=1.0;
            hud.flash=i%2==0;hud.recoil=0.5F;hud.zoom=i==ToolCount-1?3.0F:1.0F;hud.ready.fill(0.5F);
            renderer.draw(player,width,height,{},hud,&creatures);
            renderer.draw(player,width,height,{},hud,&creatures,&view);
        }
        hud.zoom=1.0F;player.state().selected=0;
        if(glGetError()!=GL_NO_ERROR) throw std::runtime_error("OpenGL gun error");
        Player fallen(state);fallen.damage(1000);
        renderer.draw(fallen,width,height,{},hud,&creatures);
        // Exercise resize, pause UI, and GPU chunk eviction, not just shader compilation.
        hud.paused=true;hud.debug=true;renderer.draw(player,width,height,{1.0F,0,false},hud);
        renderer.sync({},{});renderer.draw(player,width,height,{0.5F,20,false},hud);
        // Only the distant landscape, its skyline, and the held tool may remain.
        if(renderer.stats().drawCalls>4) throw std::runtime_error("Evicted meshes still render");
        if(glGetError()!=GL_NO_ERROR) throw std::runtime_error("OpenGL resize/eviction error");
        std::cout<<"PASS shaders, texture array, meshes, creatures, fog, HUD, death screen, resize and eviction; "
                 <<statistics.drawCalls<<" draws, "<<statistics.triangles<<" triangles, "<<colors.size()<<" scene colors\n";
        return 0;
    } catch(const std::exception& e) {std::cerr<<"Renderer test: "<<e.what()<<'\n';return 1;}
}
