# Builds hyprcapture-exclude.so against the installed Hyprland headers.
CXXFLAGS ?= -O2
all: hyprcapture-exclude.so
hyprcapture-exclude.so: main.cpp
	$(CXX) -shared -fPIC --no-gnu-unique -std=c++26 $(CXXFLAGS) -Wno-deprecated-declarations main.cpp -o $@ `pkg-config --cflags pixman-1 libdrm hyprland pangocairo libinput libudev wayland-server xkbcommon`
clean:
	rm -f hyprcapture-exclude.so
