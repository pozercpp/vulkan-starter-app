#version 450
layout(location=0) in vec3 position;
layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv;
layout(location=2) out vec2 texCoord;
layout(set=0,binding=0,std140) uniform ObjectData {
    mat4 mvp, model, normalMatrix, lightVP;
    vec4 specular, eye, ambient, lightDirection, lightColor;
} u;
layout(location=0) out vec3 worldPosition;
layout(location=1) out vec3 worldNormal;
void main() {
    texCoord=uv;
    worldPosition=(u.model*vec4(position,1)).xyz;
    worldNormal=mat3(u.normalMatrix)*normal;
    gl_Position=u.mvp*vec4(position,1);
}
