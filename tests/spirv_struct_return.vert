#version 450
layout(location = 0) in vec3 position;
layout(location = 0) out vec4 color;

struct Values { vec4 color; float scale; };

Values choose(float x) {
    if (x > 0.0) return Values(vec4(x), 2.0);
    return Values(vec4(0.25), 1.0);
}

Values nested(float x) {
    Values value = choose(x);
    value.scale += 1.0;
    return value;
}

void main() {
    Values a = nested(position.x);
    Values b = choose(position.y);
    color = a.color + b.color;
    gl_Position = vec4(position * a.scale, 1.0);
}
