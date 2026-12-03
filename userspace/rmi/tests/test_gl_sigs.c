#include "drivers/GPU/gpu_core.h"
#include "drivers/GPU/mesa_sigs.h"
#include <stdio.h>
#include <string.h>

static const char *const names[] = {
    "glClearColor", "glClear", "glViewport", "glEnable", "glDisable", "glDrawArrays", "glDrawElements",
    "glGenBuffers", "glBindBuffer", "glBufferData", "glVertexAttribPointer", "glEnableVertexAttribArray",
    "glCreateProgram", "glCreateShader", "glShaderSource", "glCompileShader", "glGetShaderiv",
    "glAttachShader", "glLinkProgram", "glGetProgramiv", "glUseProgram", "glGetUniformLocation",
    "glUniformMatrix4fv", "glUniform1f", "glGenVertexArrays", "glBindVertexArray", "glDeleteShader",
    "glDeleteProgram", "glFlush", "glFinish", "glGetError", "glGetString", NULL
};

int main(void) {
    int missing = 0;
    for (int i = 0; names[i]; i++) {
        int found = 0;
        for (int j = 0; j < GPU_CMD_GL_COUNT; j++) {
            if (mesa_gl_sigs[j].name && strcmp(mesa_gl_sigs[j].name, names[i]) == 0) { found = 1; break; }
        }
        if (!found) {
            printf("missing GL command: %s\n", names[i]);
            missing++;
        }
    }
    printf("GL signatures: %d commands checked, %d missing\n", (int)(sizeof(names) / sizeof(names[0])) - 1, missing);
    return missing ? 1 : 0;
}
