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
struct Vertex { glm::vec3 position, normal; glm::vec2 uv; };
inline std::array<Vertex,24> makeOctahedron() {
    std::array<Vertex,24> mesh{};
    for(size_t i=0;i<indices.size();i+=3) {
        auto a=vertices[indices[i]], b=vertices[indices[i+1]], c=vertices[indices[i+2]];
        auto normal=glm::normalize(glm::cross(b-a,c-a));
        mesh[i]={a,normal,{.5f,0.f}}; mesh[i+1]={b,normal,{0.f,1.f}}; mesh[i+2]={c,normal,{1.f,1.f}};
    }
    return mesh;
}

// Face corners are split for flat normals and separate UV islands.
inline constexpr auto meshIndices=[] {
    std::array<uint16_t,24> result{};
    for(uint16_t i=0;i<result.size();++i) result[i]=i;
    return result;
}();

// Two upward-facing triangles, below the octahedron's bottom vertex.
inline std::array<Vertex,6> makeFloor() {
    return {{{{-7,-1.3f,-7},{0,1,0},{0,0}}, {{-7,-1.3f,7},{0,1,0},{0,1}},
             {{7,-1.3f,7},{0,1,0},{1,1}}, {{-7,-1.3f,-7},{0,1,0},{0,0}},
             {{7,-1.3f,7},{0,1,0},{1,1}}, {{7,-1.3f,-7},{0,1,0},{1,0}}}};
}
