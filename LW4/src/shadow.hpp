#pragma once
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

inline glm::vec3 safeDirection(glm::vec3 v) {
    return glm::dot(v,v)>1e-8f?glm::normalize(v):glm::vec3(0,-1,0);
}

// A nonparallel up vector also handles a sun pointing straight down/up.
inline glm::mat4 lightViewProjection(glm::vec3 direction, float halfExtent) {
    direction=safeDirection(direction);
    auto up=std::abs(direction.y)>.99f?glm::vec3(0,0,1):glm::vec3(0,1,0);
    auto projection=glm::orthoRH_ZO(-halfExtent,halfExtent,-halfExtent,halfExtent,.1f,60.f);
    projection[1][1]*=-1;
    return projection*glm::lookAtRH(-direction*30.f,glm::vec3(0),up);
}
