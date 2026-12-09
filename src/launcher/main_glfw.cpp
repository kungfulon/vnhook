// vnhook-launcher on macOS and Linux: a GLFW window drawn with OpenGL 3.
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "app.h"
#include "backends/imgui_impl_glfw.h"
#include "backends/imgui_impl_opengl3.h"
#include "imgui.h"
#include "widgets.h"

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>  // before GL/gl.h, which GLFW includes
#endif
#if defined(__APPLE__)
#  define GL_SILENCE_DEPRECATION
#endif
#include <GLFW/glfw3.h>

#ifndef GL_CLAMP_TO_EDGE
#  define GL_CLAMP_TO_EDGE 0x812F
#endif

namespace vnhook::launcher {

bool create_texture(const unsigned char* rgba, int width, int height, Texture& out) {
    GLuint tex = 0;
    glGenTextures(1, &tex);
    if (!tex) return false;
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    out.id = static_cast<ImTextureID>(tex);
    out.width = width;
    out.height = height;
    return true;
}

void destroy_texture(Texture& tex) {
    if (tex.id != ImTextureID_Invalid) {
        GLuint t = static_cast<GLuint>(tex.id);
        glDeleteTextures(1, &t);
    }
    tex.id = ImTextureID_Invalid;
}

} // namespace vnhook::launcher

namespace {

vnhook::launcher::App* g_app = nullptr;

void on_error(int code, const char* text) {
    std::fprintf(stderr, "GLFW error %d: %s\n", code, text);
}

void on_close(GLFWwindow* window) {
    if (g_app && !g_app->request_close()) glfwSetWindowShouldClose(window, GLFW_FALSE);
}

void on_scale(GLFWwindow*, float x, float) {
#ifdef __APPLE__
    // macOS scales the framebuffer itself; ImGui's coordinates stay in points.
    (void)x;
#else
    vnhook::launcher::ui::apply_theme(x);
#endif
}

} // namespace

int main(int argc, char** argv) {
    glfwSetErrorCallback(on_error);
    if (!glfwInit()) return 1;

#if defined(__APPLE__)
    const char* glsl = "#version 150";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#else
    const char* glsl = "#version 130";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
#endif

#ifdef __APPLE__
    const float scale = 1.0f;
#else
    const float scale = ImGui_ImplGlfw_GetContentScaleForMonitor(glfwGetPrimaryMonitor());
#endif
    int ww = static_cast<int>(1240 * scale), wh = static_cast<int>(800 * scale);
    if (const GLFWvidmode* mode = glfwGetVideoMode(glfwGetPrimaryMonitor())) {
        ww = std::min(ww, static_cast<int>(mode->width * 0.9));
        wh = std::min(wh, static_cast<int>(mode->height * 0.9));
    }
    GLFWwindow* window = glfwCreateWindow(ww, wh, "vnhook", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        return 1;
    }
    glfwSetWindowSizeLimits(window, static_cast<int>(760 * scale), static_cast<int>(480 * scale), GLFW_DONT_CARE,
                            GLFW_DONT_CARE);
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    vnhook::launcher::ui::load_fonts();
    vnhook::launcher::ui::apply_theme(scale);
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init(glsl);
    glfwSetWindowCloseCallback(window, on_close);
    glfwSetWindowContentScaleCallback(window, on_scale);

    {
        std::vector<std::string> args(argv + 1, argv + argc);
        vnhook::launcher::App app(vnhook::launcher::parse_app_options(args));
        g_app = &app;
        while (!glfwWindowShouldClose(window) && !app.should_quit()) {
            // In the background (while a game is played) a few frames a second
            // keep the status current without taking CPU from the game.
            if (glfwGetWindowAttrib(window, GLFW_FOCUSED) && !glfwGetWindowAttrib(window, GLFW_ICONIFIED))
                glfwPollEvents();
            else
                glfwWaitEventsTimeout(0.25);
            if (glfwGetWindowAttrib(window, GLFW_ICONIFIED)) continue;

            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            ImGui::NewFrame();
            app.frame();
            ImGui::Render();
            int fw, fh;
            glfwGetFramebufferSize(window, &fw, &fh);
            glViewport(0, 0, fw, fh);
            glClearColor(0.078f, 0.086f, 0.106f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            glfwSwapBuffers(window);
        }
        app.shutdown();
        g_app = nullptr;
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
