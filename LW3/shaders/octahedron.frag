#version 450
layout(location=0) in vec3 worldPosition;
layout(location=1) in vec3 worldNormal;
layout(set=0,binding=0,std140) uniform ObjectData {
    mat4 mvp, model, normalMatrix;
    vec4 specular, eye, ambient, lightDirection, lightColor;
} u;
layout(location=2) in vec2 texCoord;
layout(set=0,binding=1) uniform sampler2D albedoTexture;
layout(location=0) out vec4 outColor;
vec3 safeNormalize(vec3 v) { return v*inversesqrt(max(dot(v,v),1e-12)); }
void main() {
    vec3 albedo=texture(albedoTexture,texCoord).rgb;
    vec3 N=safeNormalize(worldNormal);
    vec3 L=-u.lightDirection.xyz;
    vec3 V=safeNormalize(u.eye.xyz-worldPosition);
    vec3 H=safeNormalize(L+V);
    float diffuse=max(dot(N,L),0);
    float highlight=diffuse>0 ? pow(max(dot(N,H),0),u.specular.w) : 0;
    vec3 color=u.ambient.rgb*u.ambient.w*albedo
        +u.lightColor.rgb*u.lightColor.w*(albedo*diffuse+u.specular.rgb*highlight);
    // Swapchain uses UNORM, so encode linear lighting to display gamma here.
    outColor=vec4(pow(clamp(color,0,1),vec3(1.0/2.2)),1);
}
