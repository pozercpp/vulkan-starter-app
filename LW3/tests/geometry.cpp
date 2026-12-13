#include "../src/geometry.hpp"
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <map>
#include <utility>
int main() {
    std::map<std::pair<int,int>, int> edges;
    for (size_t i=0;i<indices.size();i+=3) {
        auto a=vertices[indices[i]], b=vertices[indices[i+1]], c=vertices[indices[i+2]];
        if (glm::dot(glm::cross(b-a,c-a),a+b+c)<=0) return 1;
        for(int j=0;j<3;++j) {
            int u=indices[i+j], v=indices[i+(j+1)%3];
            if(std::abs(glm::length(vertices[u]-vertices[v])-std::sqrt(2.f))>1e-6f) return 2;
            if(u>v) std::swap(u,v);
            ++edges[{u,v}];
        }
    }
    if(edges.size()!=12) return 3;
    for(auto edge:edges) if(edge.second!=2) return 4;
    auto mesh=makeOctahedron();
    for(size_t i=0;i<meshIndices.size();++i) {
        if(meshIndices[i]>=mesh.size()) return 9;
        auto uv=mesh[meshIndices[i]].uv;
        if(!std::isfinite(uv.x) || !std::isfinite(uv.y) || uv.x<0 || uv.x>1 || uv.y<0 || uv.y>1) return 10;
    }
    for(size_t i=0;i<meshIndices.size();i+=3) {
        auto a=mesh[meshIndices[i+1]].uv-mesh[meshIndices[i]].uv;
        auto b=mesh[meshIndices[i+2]].uv-mesh[meshIndices[i]].uv;
        if(std::abs(a.x*b.y-a.y*b.x)<1e-6f) return 11;
    }
    auto model=glm::rotate(glm::mat4(1),.7f,glm::normalize(glm::vec3(1,2,3)));
    model=glm::scale(model,glm::vec3(.4f,1.8f,.7f));
    auto normalMatrix=glm::transpose(glm::inverse(glm::mat3(model)));
    for(size_t i=0;i<mesh.size();i+=3) {
        auto n=mesh[i].normal;
        if(std::abs(glm::length(n)-1)>1e-6f || glm::dot(n,mesh[i].position)<=0) return 5;
        auto edge1=mesh[i+1].position-mesh[i].position;
        auto edge2=mesh[i+2].position-mesh[i].position;
        if(std::abs(glm::dot(n,edge1))>1e-6f || std::abs(glm::dot(n,edge2))>1e-6f) return 6;
        for(size_t j=0;j<3;++j) if(glm::length(mesh[i+j].normal-n)>1e-6f) return 7;
        auto transformedNormal=glm::normalize(normalMatrix*n);
        if(std::abs(glm::dot(transformedNormal,glm::mat3(model)*edge1))>1e-5f ||
           std::abs(glm::dot(transformedNormal,glm::mat3(model)*edge2))>1e-5f) return 8;
    }
    std::cout << "Regular closed octahedron: 6 vertices, 12 edges, 8 outward faces\n";
}
