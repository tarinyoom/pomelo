!IFNDEF CFG
CFG = debug
!ENDIF

!IFNDEF DXC
DXC = dxc
!ENDIF

OUT = build\$(CFG)
APP = src\application
GFX = src\graphics
GUI = vendor\imgui
SHADERS = shaders
GENERATED = $(OUT)\shaders

FLAGS = /nologo /std:c++20 /EHsc /W4 /permissive- /Zc:__cplusplus /utf-8 \
    /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_WIN32_WINNT=0x0A00 \
    /Isrc /I$(GUI) /I$(GUI)\backends /I$(GENERATED)
LIBS = d3d12.lib dxgi.lib d3dcompiler.lib user32.lib gdi32.lib imm32.lib dwmapi.lib

!IF "$(CFG)" == "release"
CXXFLAGS = $(FLAGS) /O2 /MD /DNDEBUG
LINKFLAGS = /OPT:REF /OPT:ICF
DXCFLAGS = -HV 2021 -O3
!ELSEIF "$(CFG)" == "debug"
CXXFLAGS = $(FLAGS) /Od /Z7 /MDd
LINKFLAGS = /DEBUG
DXCFLAGS = -HV 2021 -Od
!ELSE
!ERROR CFG must be debug or release.
!ENDIF

APP_OBJS = $(OUT)\application.obj $(OUT)\window.obj $(OUT)\settings.obj $(OUT)\input_deck.obj
GFX_OBJS = $(OUT)\d3d12_backend.obj $(OUT)\gpu.obj $(OUT)\solver.obj $(OUT)\volume_view.obj \
    $(OUT)\initial_conditions.obj $(OUT)\uniform_grid.obj
GUI_OBJS = $(OUT)\imgui.obj $(OUT)\imgui_draw.obj $(OUT)\imgui_tables.obj \
    $(OUT)\imgui_widgets.obj $(OUT)\imgui_impl_win32.obj $(OUT)\imgui_impl_dx12.obj
OBJS = $(APP_OBJS) $(GFX_OBJS) $(GUI_OBJS)
DXIL_HEADERS = $(GENERATED)\advect_cs.hpp $(GENERATED)\divergence_cs.hpp \
    $(GENERATED)\smoke_cs.hpp $(GENERATED)\pressure_cs.hpp $(GENERATED)\pressure_reduce_cs.hpp \
    $(GENERATED)\pressure_statistics_cs.hpp $(GENERATED)\pressure_normalize_cs.hpp \
    $(GENERATED)\projection_cs.hpp $(GENERATED)\cube_vs.hpp $(GENERATED)\cube_ps.hpp

all: $(OUT)\pomelo.exe

release:
	"$(MAKE)" /nologo CFG=release all

clean:
	@if exist build rmdir /s /q build

capture: $(OUT)\pomelo_capture.exe

test-gpu: $(OUT)\d3d12_solver_test.exe
	$(OUT)\d3d12_solver_test.exe

test: $(OUT)\input_deck_test.exe $(OUT)\uniform_grid_test.exe
	$(OUT)\input_deck_test.exe inputs
	$(OUT)\uniform_grid_test.exe

$(OUT)\pomelo.exe: $(OUT)\main.obj $(OBJS)
	link /nologo $(LINKFLAGS) /OUT:$@ $(OUT)\main.obj $(OBJS) $(LIBS)

$(OUT)\pomelo_capture.exe: $(OUT)\capture.obj $(OBJS)
	link /nologo $(LINKFLAGS) /OUT:$@ $(OUT)\capture.obj $(OBJS) $(LIBS)

$(OUT)\input_deck_test.exe: $(OUT)\input_deck_test.obj $(OUT)\input_deck.obj $(OUT)\settings.obj $(OUT)\initial_conditions.obj $(OUT)\uniform_grid.obj $(OUT)\solver.obj $(OUT)\gpu.obj
	link /nologo $(LINKFLAGS) /OUT:$@ $** $(LIBS)

$(OUT)\d3d12_solver_test.exe: $(OUT)\d3d12_solver_test.obj $(OUT)\solver.obj $(OUT)\gpu.obj $(OUT)\initial_conditions.obj $(OUT)\uniform_grid.obj
	link /nologo $(LINKFLAGS) /OUT:$@ $** $(LIBS)

$(OUT)\uniform_grid_test.exe: $(OUT)\uniform_grid_test.obj $(OUT)\uniform_grid.obj
	link /nologo $(LINKFLAGS) /OUT:$@ $**

{src\application}.cpp{$(OUT)}.obj:
	cl $(CXXFLAGS) /c $< /Fo$@

{src\graphics}.cpp{$(OUT)}.obj:
	cl $(CXXFLAGS) /c $< /Fo$@

{vendor\imgui}.cpp{$(OUT)}.obj:
	cl $(CXXFLAGS) /c $< /Fo$@

{vendor\imgui\backends}.cpp{$(OUT)}.obj:
	cl $(CXXFLAGS) /c $< /Fo$@

{tests}.cpp{$(OUT)}.obj:
	cl $(CXXFLAGS) /c $< /Fo$@

{tools}.cpp{$(OUT)}.obj:
	cl $(CXXFLAGS) /c $< /Fo$@

$(APP_OBJS) $(GFX_OBJS) $(OUT)\main.obj $(OUT)\capture.obj $(OUT)\input_deck_test.obj $(OUT)\uniform_grid_test.obj $(OUT)\d3d12_solver_test.obj: Makefile $(OUT)\.dirs $(APP)\*.hpp $(GFX)\*.hpp
$(OUT)\d3d12_backend.obj $(OUT)\solver.obj $(OUT)\volume_view.obj $(OUT)\gpu.obj: $(DXIL_HEADERS)
$(GUI_OBJS) $(OUT)\window.obj $(OUT)\application.obj $(OUT)\d3d12_backend.obj: Makefile $(OUT)\.dirs $(GUI)\*.h $(GUI)\backends\*.h

$(OUT)\.dirs:
	@if not exist "$(GENERATED)" mkdir "$(GENERATED)"
	@type nul > "$@"

$(GENERATED)\advect_cs.hpp: $(SHADERS)\advect.comp.hlsl $(SHADERS)\volume_sampling.hlsli Makefile $(OUT)\.dirs
	"$(DXC)" $(DXCFLAGS) -T cs_6_0 -E main -Fo "$(@R).dxil" -Fh "$@" -Vn advect_cs $(SHADERS)\advect.comp.hlsl

$(GENERATED)\divergence_cs.hpp: $(SHADERS)\divergence.comp.hlsl Makefile $(OUT)\.dirs
	"$(DXC)" $(DXCFLAGS) -T cs_6_0 -E main -Fo "$(@R).dxil" -Fh "$@" -Vn divergence_cs $(SHADERS)\divergence.comp.hlsl

$(GENERATED)\smoke_cs.hpp: $(SHADERS)\smoke.comp.hlsl Makefile $(OUT)\.dirs
	"$(DXC)" $(DXCFLAGS) -T cs_6_0 -E main -Fo "$(@R).dxil" -Fh "$@" -Vn smoke_cs $(SHADERS)\smoke.comp.hlsl

$(GENERATED)\pressure_cs.hpp: $(SHADERS)\pressure.comp.hlsl $(SHADERS)\pressure_interface.hlsli Makefile $(OUT)\.dirs
	"$(DXC)" $(DXCFLAGS) -T cs_6_0 -E main -Fo "$(@R).dxil" -Fh "$@" -Vn pressure_cs $(SHADERS)\pressure.comp.hlsl

$(GENERATED)\pressure_reduce_cs.hpp: $(SHADERS)\pressure_reduce.comp.hlsl $(SHADERS)\pressure_interface.hlsli Makefile $(OUT)\.dirs
	"$(DXC)" $(DXCFLAGS) -T cs_6_0 -E main -Fo "$(@R).dxil" -Fh "$@" -Vn pressure_reduce_cs $(SHADERS)\pressure_reduce.comp.hlsl

$(GENERATED)\pressure_statistics_cs.hpp: $(SHADERS)\pressure_statistics.comp.hlsl $(SHADERS)\pressure_interface.hlsli Makefile $(OUT)\.dirs
	"$(DXC)" $(DXCFLAGS) -T cs_6_0 -E main -Fo "$(@R).dxil" -Fh "$@" -Vn pressure_statistics_cs $(SHADERS)\pressure_statistics.comp.hlsl

$(GENERATED)\pressure_normalize_cs.hpp: $(SHADERS)\pressure_normalize.comp.hlsl $(SHADERS)\pressure_interface.hlsli Makefile $(OUT)\.dirs
	"$(DXC)" $(DXCFLAGS) -T cs_6_0 -E main -Fo "$(@R).dxil" -Fh "$@" -Vn pressure_normalize_cs $(SHADERS)\pressure_normalize.comp.hlsl

$(GENERATED)\projection_cs.hpp: $(SHADERS)\projection.comp.hlsl Makefile $(OUT)\.dirs
	"$(DXC)" $(DXCFLAGS) -T cs_6_0 -E main -Fo "$(@R).dxil" -Fh "$@" -Vn projection_cs $(SHADERS)\projection.comp.hlsl

$(GENERATED)\cube_vs.hpp: $(SHADERS)\cube.vert.hlsl $(SHADERS)\cube_interface.hlsli Makefile $(OUT)\.dirs
	"$(DXC)" $(DXCFLAGS) -T vs_6_0 -E main -Fo "$(@R).dxil" -Fh "$@" -Vn cube_vs $(SHADERS)\cube.vert.hlsl

$(GENERATED)\cube_ps.hpp: $(SHADERS)\cube.frag.hlsl $(SHADERS)\cube_interface.hlsli $(SHADERS)\volume_sampling.hlsli Makefile $(OUT)\.dirs
	"$(DXC)" $(DXCFLAGS) -T ps_6_0 -E main -Fo "$(@R).dxil" -Fh "$@" -Vn cube_ps $(SHADERS)\cube.frag.hlsl

# Optional CPython extension. The packaging adapter supplies interpreter-specific paths.
!IFDEF PYTHON_OUTPUT
python-extension: $(OBJS)
	cl $(CXXFLAGS) /bigobj /D_CRT_SECURE_NO_WARNINGS /DNB_COMPACT_ASSERTIONS /I"$(PYTHON_INCLUDE)" /I"$(NANOBIND_ROOT)\include" /I"$(NANOBIND_ROOT)\ext\robin_map\include" /c "$(PYTHON_BINDINGS)" /Fo$(OUT)\bindings.obj
	cl $(CXXFLAGS) /bigobj /D_CRT_SECURE_NO_WARNINGS /DNB_COMPACT_ASSERTIONS /I"$(PYTHON_INCLUDE)" /I"$(NANOBIND_ROOT)\include" /I"$(NANOBIND_ROOT)\ext\robin_map\include" /c "$(NANOBIND_ROOT)\src\nb_combined.cpp" /Fo$(OUT)\nb_combined.obj
	link /nologo /DLL $(LINKFLAGS) /OUT:"$(PYTHON_OUTPUT)" /IMPLIB:$(OUT)\pomelo_python.lib $(OBJS) $(OUT)\bindings.obj $(OUT)\nb_combined.obj "$(PYTHON_LIB)" $(LIBS)
!ENDIF
