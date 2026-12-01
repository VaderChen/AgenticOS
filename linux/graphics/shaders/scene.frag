#version 450
layout(location=0) in vec4 vertex_color;
layout(location=0) out vec4 result;
void main() { result=vertex_color; }
