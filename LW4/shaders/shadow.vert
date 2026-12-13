#version 450
layout(location=0) in vec3 position;
layout(set=0,binding=0,std140) uniform ObjectData {
    mat4 mvp, model, normalMatrix, lightVP;
    vec4 specular, eye, ambient, lightDirection, lightColor;
} u;
void main() { gl_Position=u.lightVP*u.model*vec4(position,1); }
