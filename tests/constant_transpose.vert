#version 450

// Global const initializers require folding, including after matrix multiplication.
const mat3 basis = mat3(0, 1, 0, -1, 0, 0, 0, 0, 1);
const mat3 rotated = transpose(basis * mat3(1.0));
const mat3x2 rect = transpose(mat2x3(1, 2, 3, 4, 5, 6));

// Turn an incorrect layout or stride into a compile error.
float checkSquare[rotated == mat3(0, -1, 0, 1, 0, 0, 0, 0, 1) ? 1 : -1];
float checkRect[rect == mat3x2(1, 4, 2, 5, 3, 6) ? 1 : -1];

void main() {
    gl_Position = vec4(rotated[0], 1.0);
}
