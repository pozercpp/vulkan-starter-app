#include "../src/shadow.hpp"
#include "../src/geometry.hpp"
#include <cmath>
#include <iostream>

int main() {
    for(auto direction:{glm::vec3(0),glm::vec3(0,-1,0),glm::vec3(0,1,0),glm::vec3(-1,-1,-1)}) {
        auto vp=lightViewProjection(direction,8);
        for(int i=0;i<4;++i) for(int j=0;j<4;++j) if(!std::isfinite(vp[i][j])) return 1;
        auto center=vp*glm::vec4(0,0,0,1);
        if(std::abs(center.x)>1e-5f || std::abs(center.y)>1e-5f || center.z<=0 || center.z>=1) return 2;
        auto towardsLight=vp*glm::vec4(-safeDirection(direction),1);
        if(towardsLight.z>=center.z) return 3;
    }
    auto small=lightViewProjection({0,-1,0},4)*glm::vec4(2,0,0,1);
    auto large=lightViewProjection({0,-1,0},8)*glm::vec4(2,0,0,1);
    if(std::abs(small.x-2*large.x)>1e-5f) return 4;
    auto floor=makeFloor();
    for(int i=0;i<6;i+=3) {
        auto n=glm::cross(floor[i+1].position-floor[i].position,floor[i+2].position-floor[i].position);
        if(n.y<=0) return 5;
        for(int j=0;j<3;++j) if(floor[i+j].position.y>=-1 || floor[i+j].normal!=glm::vec3(0,1,0)) return 6;
    }
    std::cout << "Light projection, degenerate directions and floor geometry: OK\n";
}
