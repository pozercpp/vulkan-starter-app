#pragma once
#include <array>
#include <cstdint>
#include <glm/glm.hpp>

inline const std::array<glm::vec3, 6> vertices = {{
    {1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1}
}};
inline constexpr std::array<uint16_t, 24> indices = {{
    2,4,0, 2,1,4, 2,5,1, 2,0,5,
    3,0,4, 3,4,1, 3,1,5, 3,5,0
}};

// Flat shading: duplicate corners so each face has its own outward normal.
struct Vertex { glm::vec3 position, normal; };
inline std::array<Vertex,24> makeOctahedron() {
    std::array<Vertex,24> mesh{};
    for(size_t i=0;i<indices.size();i+=3) {
        auto a=vertices[indices[i]], b=vertices[indices[i+1]], c=vertices[indices[i+2]];
        auto normal=glm::normalize(glm::cross(b-a,c-a));
        mesh[i]={a,normal}; mesh[i+1]={b,normal}; mesh[i+2]={c,normal};
    }
    return mesh;
}
