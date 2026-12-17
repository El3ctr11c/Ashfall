#include <exception>
#include <iostream>
void testTerrain();
void testWorld();
void testPlayer();
void testCreatures();
void testConfig();
int main() {
    try {
        testTerrain();std::cout<<"PASS terrain + greedy meshing\n";
        testWorld();std::cout<<"PASS persistence + streaming\n";
        testPlayer();std::cout<<"PASS physics + gameplay\n";
        testCreatures();std::cout<<"PASS creatures + combat\n";
        testConfig();std::cout<<"PASS configuration\n";
        return 0;
    } catch(const std::exception& e) {std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
}
