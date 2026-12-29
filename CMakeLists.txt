cmake_minimum_required(VERSION 3.28)
project(bw1native LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(BW1_DECOMP_DIR ${CMAKE_SOURCE_DIR}/external/bw1-decomp CACHE PATH "bw1-decomp checkout")
set(BW1_VERSION BW1W120 CACHE STRING "Game version to build")
option(BW1_SANITIZE "Build with AddressSanitizer and UBSan" OFF)

find_package(SDL3 REQUIRED CONFIG)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(ZLIB REQUIRED)
if(EXISTS ${CMAKE_SOURCE_DIR}/.venv/bin/python)
  set(BW1_PYTHON ${CMAKE_SOURCE_DIR}/.venv/bin/python)
else()
  set(BW1_PYTHON ${Python3_EXECUTABLE})
endif()

# --- Upstream unit list -------------------------------------------------------------------------
set(BW1_UNITS_JSON ${CMAKE_BINARY_DIR}/units.json)
set(BW1_UNITS_CMAKE ${CMAKE_BINARY_DIR}/units.cmake)
execute_process(
  COMMAND ${BW1_PYTHON} ${CMAKE_SOURCE_DIR}/tools/dump_units.py --decomp ${BW1_DECOMP_DIR} --version ${BW1_VERSION} -o ${BW1_UNITS_JSON}
  COMMAND_ERROR_IS_FATAL ANY)
execute_process(
  COMMAND ${BW1_PYTHON} ${CMAKE_SOURCE_DIR}/tools/gen_units_cmake.py ${BW1_UNITS_JSON} ${CMAKE_SOURCE_DIR}/native/skip-units.txt ${BW1_UNITS_CMAKE}
  COMMAND_ERROR_IS_FATAL ANY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  ${BW1_DECOMP_DIR}/configure.py ${CMAKE_SOURCE_DIR}/native/skip-units.txt)
include(${BW1_UNITS_CMAKE})

# --- Upstream headers we take as they are --------------------------------------------------------
# The decomp's include/ also holds MSVC-only shims (assert.h, stdint.h, uchar.h) that must not
# shadow the host's, so only the portable parts are exposed, through a generated directory.
set(BW1_UPSTREAM_INCLUDE ${CMAKE_BINARY_DIR}/upstream-include)
file(MAKE_DIRECTORY ${BW1_UPSTREAM_INCLUDE})
foreach(item chlasm re_common.h d3dtypes.h ddraw.h)
  file(CREATE_LINK ${BW1_DECOMP_DIR}/include/${item} ${BW1_UPSTREAM_INCLUDE}/${item} SYMBOLIC)
endforeach()

# --- Flags for decompiled code -------------------------------------------------------------------
add_library(bw1_decomp_flags INTERFACE)
target_include_directories(bw1_decomp_flags INTERFACE
  ${CMAKE_SOURCE_DIR}/compat/include
  ${BW1_UPSTREAM_INCLUDE}
  ${BW1_DECOMP_DIR}/src)
target_compile_definitions(bw1_decomp_flags INTERFACE
  BW1_NATIVE=1
  BUILD_VERSION=2
  VERSION_${BW1_VERSION}
  NDEBUG=1
  SOURCE_DIRECTORY=\"\"
  RELEASED_HEADERS_DIRECTORY=\"\")
target_compile_options(bw1_decomp_flags INTERFACE
  -fms-extensions
  -fsigned-char          # MSVC's char is signed; AArch64's is not
  -fshort-wchar          # wchar_t is UTF-16 in the game's code and data files
  -fno-strict-aliasing
  -fwrapv
  -fno-delete-null-pointer-checks
  -ffp-contract=off       # x87 rounds after every operation; AArch64 would fuse a * b + c
  -w
  -include ${CMAKE_SOURCE_DIR}/compat/include/bw1_native_prelude.h
  # MSVC 6 C++: no two-phase lookup, implicit typename, forward enums. -fms-compatibility drops
  # __GNUC__, which makes the macOS SDK declare an incompatible va_list, so it is restored.
  $<$<COMPILE_LANGUAGE:CXX>:-fms-compatibility -fms-compatibility-version=19.40 -fdelayed-template-parsing -D__GNUC__=4 -D__GNUC_MINOR__=2>
  $<$<COMPILE_LANGUAGE:CXX>:-Wno-c++11-narrowing -Wno-register -Wno-address-of-temporary>)
target_link_libraries(bw1_decomp_flags INTERFACE SDL3::SDL3 ZLIB::ZLIB)

if(BW1_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize=return -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

option(BW1_UNREAL_BRIDGE "Enable the native Unreal frame bridge" OFF)
option(BW1_BRIDGE_CHECK "Compare what the game draws with what the bridge sends (slow)" OFF)

# Compile a copy of one of the game's sources that calls the bridge too. The fork stays as it is.
# After the header that declares the calls come pairs of an expression and its replacement.
function(bw1_hook unit header)
  set(original ${BW1_DECOMP_DIR}/src/${unit}.cpp)
  get_filename_component(name ${unit} NAME)
  get_filename_component(folder ${original} DIRECTORY)
  set(hooked ${CMAKE_BINARY_DIR}/generated/${name}.cpp)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${original})
  file(READ ${original} source)
  set(i 2)
  while(i LESS ARGC)
    math(EXPR next "${i} + 1")
    set(from "${ARGV${i}}")
    string(REGEX MATCH "${from}" found "${source}")
    if(NOT found)
      message(FATAL_ERROR "Found no ${from} in ${original}")
    endif()
    string(REGEX REPLACE "${from}" "${ARGV${next}}" source "${source}")
    math(EXPR i "${i} + 2")
  endwhile()
  file(CONFIGURE OUTPUT ${hooked} CONTENT "#include <${header}>\n@source@" @ONLY)
  foreach(prop COMPILE_DEFINITIONS COMPILE_OPTIONS INCLUDE_DIRECTORIES)
    get_source_file_property(value ${original} ${prop})
    if(value)
      set_property(SOURCE ${hooked} PROPERTY ${prop} "${value}")
    endif()
  endforeach()
  set_property(SOURCE ${hooked} APPEND PROPERTY INCLUDE_DIRECTORIES ${folder} ${CMAKE_SOURCE_DIR}/src/bridge)
  foreach(lib ${BW1_UNIT_LIBS})
    if(${original} IN_LIST BW1_UNITS_${lib})
      list(REMOVE_ITEM BW1_UNITS_${lib} ${original})
      list(APPEND BW1_UNITS_${lib} ${hooked})
      set(BW1_UNITS_${lib} ${BW1_UNITS_${lib}} PARENT_SCOPE)
    endif()
  endforeach()
endfunction()

if(BW1_UNREAL_BRIDGE)
  set(add "->Add(For)?Drawing[(]")
  set(extra "bw1::bridge::Extra(\\1), \\0")
  bw1_hook(Black/CameraModeNew3 extra.h
    "SetSize[(]size[)];[ \t\n]*TriconSprite->Draw[(][)]" "\\0, bw1::bridge::Symbol(*TriconSprite)"
    "if [(]ElapsedTime <= FlyAccelerateTime[)]"
    "flyTime = bw1::bridge::FlyTime(flyTime, Global_00c5b0f0 || Global_00c5b0ec || Global_00c5b0b0, pushed || local_4b,
	                               origin, originDest, HeadingDistance, dt, ElapsedTime, FlyAccelerateTime);
	\\0")
  bw1_hook(Black/Creature3D extra.h
    "eyeball->SetColorSpecular[(][^)]*[)]" "\\0, bw1::bridge::Extra(eyeball, this, 1 + eye)"
    "eyelid->specular = DynamicShadow->specular" "\\0, bw1::bridge::Extra(eyelid, this, 3 + eye)")
  bw1_hook(Black/CitadelHeart extra.h
    "(BeamObject)${add}" "${extra}" "(leash->collar)${add}" "${extra}" "(entrance->lanterns.[01].)${add}" "${extra}")
  bw1_hook(Black/DrawingObject extra.h
    "(ScaffoldPreview)${add}" "${extra}" "SetupThing::Draw(TextA|Box|BevBox)[(]" "bw1::bridge::Draw\\1(")
  bw1_hook(Black/Interface extra.h
    "void GInterface::ProcessFrameUpdates[(][)]\n{" "\\0\nbw1::bridge::Drawn();")
  bw1_hook(Black/InterfaceMessage extra.h
    "PlayBackStartTime = NextPlayBack[(]true, NULL[)];" "bw1::bridge::Demonstration(file); \\0"
    "if [(]!single_record && record.RenderTime - PlayBackStartTime > time - PlayBackStartRenderTime[)][ \t\n]*{"
    "\\0\nbw1::bridge::Demonstrate(time - PlayBackStartRenderTime);")
  bw1_hook(Black/JCMisc extra.h
    "(Boat|Cow|GrainPile|Sailor)${add}" "${extra}" "\tHand->Draw[(][)]" "\tbw1::bridge::Extra(Hand), Hand->Draw()")
  bw1_hook(Black/LandFeature extra.h "(dinosaur|object|s_worm|s_worm_hole)${add}" "${extra}")
  bw1_hook(Black/PSysMagicSystem extra.h "(GameObject)${add}" "${extra}")
  bw1_hook(Black/Scaffold extra.h "(HandObject)${add}" "${extra}")
  bw1_hook(Black/PCMain extra.h "screenWidth &= ~1;" "bw1::bridge::Screen(screenWidth, screenHeight); \\0")
  bw1_hook(Black/ScriptHighlight extra.h "(Beam)${add}" "${extra}")
  bw1_hook(Black/ShowNeeds extra.h "(object)${add}" "${extra}")
  bw1_hook(Lionhead/LHAudio/ver7.0/LHAudioSample extra.h
    "(QSWaveMixSetVolume[(]QMixer, ([a-z]+)->Channel, 0, 0[)];[ \t\n]*)Sleep[(]"
    "\\1bw1::bridge::FadeOut(QMixer, \\2->Channel, ")
  bw1_hook(Lionhead/LH3DLib/development/Leash extra.h
    "void Leash::Draw[(][)]\n{" "\\0\nbw1::bridge::Rope(*this);")
  bw1_hook(Lionhead/LH3DLib/development/LH3DHair extra.h
    "colour.Set[(]LH3D_COLOR_OPAQUE, red, green, blue[)]"
    "\\0, bw1::bridge::Hair(*this, colour.GetColor(), thickness)")
  # The game's effects.
  bw1_hook(Lionhead/LH3DLib/development/LH3DSprite extra.h
    "void LH3DSprite::Draw[(][)]\n{" "\\0\nbw1::bridge::Sprite(*this);"
    "local[.]RotateY[(]angle[)];[ \t\n]*}" "\\0\nbw1::bridge::SpriteOn(*this, local, false);")
  bw1_hook(Lionhead/LH3DLib/development/LightSheet extra.h
    "LH3DTech::g_local_to_clipping[.]Set[(]matrix[)];"
    "bw1::bridge::SpriteOn(*reinterpret_cast<LH3DSprite*>(this), matrix, (Flags & LH3D_ORIENT_SPRITE_FLAG_VERTICAL) != 0); \\0"
    "LH3DTech::Draw3DWorldTriangle[(]NumVertices, Points, Colours, UVs"
    "bw1::bridge::Triangles(NumVertices, Points, Colours, 1, UVs, NumIndices / 3, Indices, LH3DAtmos::mat1); \\0")
  bw1_hook(Black/PSysDraw extra.h
    "GetMaterial[(][)][)];[ \t\n]*LH3DRender::g_b_need_anim_uv = false;"
    "\\0\nbw1::bridge::Triangles(points.GetSize(), points.GetMemBuffer(), colours.GetMemBuffer(), 2, (float*)uvs.GetMemBuffer(), triangleCount, indices, ((ParticleChainCreator*)Creator)->GetMaterial(), ScrollOffset);")
  bw1_hook(Lionhead/LH3DLib/development/LH3DWeather extra.h
    "Draw2[(]x, z, 0[.]0f, RAIN_CELL_LINES, alpha[)];"
    "bw1::bridge::Rain(x, LH3DIsland::GetAltitude(LH3DMapCoords(x, z)), z, alpha, LH3DAtmos::cloudheight); \\0")
  bw1_hook(Black/helpdude extra.h
    "LH3DTech::Draw3DWorldTriangle[(]HELPDUDE_TRAIL_VERTICES"
    "bw1::bridge::Triangles(HELPDUDE_TRAIL_VERTICES, s_TrailPositions, s_TrailColours, 1, s_TrailUVs, HELPDUDE_TRAIL_TRIANGLES, s_TrailIndices, material); \\0")
  bw1_hook(Black/SpotVisualAlex extra.h
    "LH3DTech::Draw3DWorldTriangle[(]count [*] 2"
    "bw1::bridge::Triangles(count * 2, LH3DAtmos::v_pnt[LH3D_ATMOS_BUFFER_SHARED], LH3DAtmos::v_col[LH3D_ATMOS_BUFFER_SHARED], 1, LH3DAtmos::v_uv[LH3D_ATMOS_BUFFER_SHARED], (count - 1) * 2, LH3DAtmos::v_idx[LH3D_ATMOS_BUFFER_SHARED], material); \\0")
  # What is written on the screen.
  bw1_hook(Black/CreditText extra.h
    "void CreditTextItem::Draw[(][)]\n{" "\\0\nbw1::bridge::Rows rows;"
    "SetupThing::DrawBox[(]" "bw1::bridge::DrawBox(")
  bw1_hook(Black/GatheringText extra.h
    "void Bubble::Draw[(][)]\n{" "\\0\nbw1::bridge::Rows rows;"
    "GatheringText::DrawBubble[(](left, top, right, bottom), z, (cornerSize, tailX, TailOnRight, colour)"
    "bw1::bridge::Balloon(\\1, \\2, CanScrollUp, CanScrollDown), \\0")
  bw1_hook(Black/HelpText extra.h
    "Font->DrawTextRaw[(]word, "
    "bw1::bridge::Word(word, region.X1() + x, width, region.Y1() + y + y_offset, TextSize, colour, region),
			\\0"
    "float pitch = acos" "bw1::bridge::Paused(texts[CurrentState], distance, fade, y); \\0")
  bw1_hook(Black/camerahelp extra.h
    "bool32_t isRight = false"
    "bw1::bridge::PromptPlace at{x, (align & KEYALIGN_AT_HAND) == KEYALIGN_AT_HAND ? y : y + size / 2}; \\0"
    "\n\tif [(]alpha[)]\n"
    "\n\tat.left = isRight, at.icon = iconX, at.width = iconWidth, at.text = textX, at.text_size = textSize;
	bw1::bridge::Prompt(at, anim_type, key, mouse_type, label, text, align, size, textColour->GetColor(),
	                    iconColour->GetColor());\\0")
  bw1_hook(Black/villagernames extra.h
    "void VillagerName::Draw[(][)]\n{" "\\0\nbw1::bridge::Name(*this);")
  bw1_hook(Lionhead/LH3DLib/development/LH3DDivers extra.h
    "LH3DColor shadow[(]0, 0, 0, alpha[)];"
    "bw1::bridge::Text(Text, screenX, screenY, EUREKA_TEXT_SIZE, Colour); \\0"
    "bulb->DrawWithClipping[(]" "bw1::bridge::Extra(bulb), \\0")
  bw1_hook(Lionhead/LH3DLib/development/LH3DText extra.h
    "LH3DColor shadow[(]0, 0, 0, alpha[)];"
    "bw1::bridge::Text(text, x - width, y, VALUE_SPINNER_TEXT_SIZE, color); \\0"
    "DrawTextRaw[(]text, count, x_min[^,]*, y - size, z, size, &color_top"
    "bw1::bridge::Row(text, count, centred ? x_min + box_width * .5f : x_min, y - size, size, color_top,
					                  color_bottom, centred),
					\\0")
  if(BW1_BRIDGE_CHECK)
    # Every mesh ends up in one of LH3DPrimitive's functions, some of them after a detour through
    # the Z sorter.
    set(ways "Lit|Complex|Froz|Snow|EnvMap|RefMap|CutByPlane|WithVertical|Unclipped|InBuild|SpecialLight|Unlit|Cage|VolLight|LightMap|[(]")
    bw1_hook(Lionhead/LH3DLib/development/LH3DPrimitive check.h
      "(\nvoid [_a-z ]*LH3DPrimitive::Draw(${ways})[^{]*{)" "\\1\nbw1::bridge::Drew(this);")
    bw1_hook(Lionhead/LH3DLib/development/LH3DObject check.h
      "\nvoid LH3DMeshedObject::AddDrawing[(][)]\n{" "\\0\nbw1::bridge::Queued(this);")
  endif()
endif()

# What the compiler launcher consists of.
set(BW1_LAUNCHER_FILES ${CMAKE_SOURCE_DIR}/tools/x87_single.py ${CMAKE_SOURCE_DIR}/tools/float_orders.json)
foreach(module expressions factors inlining ir_types)
  list(APPEND BW1_LAUNCHER_FILES ${CMAKE_SOURCE_DIR}/tools/float_orders_lib/${module}.py)
endforeach()

foreach(lib ${BW1_UNIT_LIBS})
  add_library(bw1_${lib} OBJECT ${BW1_UNITS_${lib}})
  target_link_libraries(bw1_${lib} PRIVATE bw1_decomp_flags)
  # MSVC's random numbers (compat/src/crt.cpp), one sequence for each original module.
  if(lib MATCHES "^(LHAudio|LHDialog|LHLog|LHMultiplayer)$")
    set(module ${lib})
  else()
    set(module runblack)
  endif()
  target_compile_definitions(bw1_${lib} PRIVATE
    rand=rand_${module} srand=srand_${module} qsort=bw1_qsort bsearch=bw1_bsearch)
  # The original computes doubles with single precision.
  set_target_properties(bw1_${lib} PROPERTIES
    C_COMPILER_LAUNCHER "${BW1_PYTHON};${CMAKE_SOURCE_DIR}/tools/x87_single.py"
    CXX_COMPILER_LAUNCHER "${BW1_PYTHON};${CMAKE_SOURCE_DIR}/tools/x87_single.py")
  set_property(SOURCE ${BW1_UNITS_${lib}} APPEND PROPERTY OBJECT_DEPENDS "${BW1_LAUNCHER_FILES}")
endforeach()
# Other translation units call these inline/template functions by external name.
# Keep the emitted definitions when Release optimization would inline every local use.
set_source_files_properties(
  ${BW1_DECOMP_DIR}/src/Lionhead/LHLib/ver5.0/LHScript.cpp
  ${BW1_DECOMP_DIR}/src/Black/PCMain.cpp
  ${BW1_DECOMP_DIR}/src/Black/GameOSFile.cpp
  PROPERTIES COMPILE_OPTIONS "$<$<NOT:$<CONFIG:Debug>>:-fno-inline>")
# LHAudio's project also searched the LHFile library it was built against (LHReleasedFile.h).
target_include_directories(bw1_LHAudio PRIVATE ${BW1_DECOMP_DIR}/src/Lionhead/LHFile/ver3.0)

# Limit the CRT time() shim to game sources that read the calendar. Do not
# interpose libc in the host process or redefine time in platform headers.
set_property(SOURCE
  ${BW1_DECOMP_DIR}/src/Black/Config.cpp
  ${BW1_DECOMP_DIR}/src/Black/Game.cpp
  ${BW1_DECOMP_DIR}/src/Black/GameStats.cpp
  ${BW1_DECOMP_DIR}/src/Black/GenerateCreatureHTML.cpp
  ${BW1_DECOMP_DIR}/src/Black/MusicMood.cpp
  ${BW1_DECOMP_DIR}/src/Black/SaveGameRoom.cpp
  ${BW1_DECOMP_DIR}/src/Black/ScriptTime.cpp
  ${BW1_DECOMP_DIR}/src/Black/SpookyVoices.cpp
  ${BW1_DECOMP_DIR}/src/Lionhead/LH3DLib/development/LH3DDivers.cpp
  ${BW1_DECOMP_DIR}/src/Lionhead/LH3DLib/development/LH3DSky.cpp
  ${BW1_DECOMP_DIR}/src/Lionhead/LHAudio/ver7.0/LHAudioAtmos.cpp
  ${BW1_DECOMP_DIR}/src/Lionhead/LHAudio/ver7.0/LHAudioSample.cpp
  ${BW1_DECOMP_DIR}/src/Lionhead/LHAudio/ver7.0/LHAudioSystem.cpp
  ${BW1_DECOMP_DIR}/src/Lionhead/LHMultiplayer/ver4.0/LHDatabase.cpp
  ${BW1_DECOMP_DIR}/src/Lionhead/LHMultiplayer/ver4.0/LHHttp.cpp
  ${BW1_DECOMP_DIR}/src/Lionhead/LHMultiplayer/ver4.0/LHMail.cpp
  ${BW1_DECOMP_DIR}/src/Lionhead/LHMultiplayer/ver4.0/LHPOP3.cpp
  APPEND PROPERTY COMPILE_OPTIONS -include ${CMAKE_SOURCE_DIR}/compat/include/bw1_game_clock.h)

# DrawSea reuses the previous scanline's endpoints for rays parallel to the
# sea. On the first scanline the empty LHPoint constructor leaves stack data
# in both endpoints, changing the water texture at the horizon across runs.
set_property(SOURCE ${BW1_DECOMP_DIR}/src/Lionhead/LH3DLib/development/LH3DWater.cpp
  APPEND PROPERTY COMPILE_OPTIONS -ftrivial-auto-var-init=zero)

# --- Native implementations kept in the fork (game logic upstream has not decompiled yet) --------
file(GLOB_RECURSE BW1_FORK_NATIVE_SOURCES CONFIGURE_DEPENDS ${BW1_DECOMP_DIR}/native/*.cpp ${BW1_DECOMP_DIR}/native/*.c)
add_library(bw1_fork_native OBJECT ${BW1_FORK_NATIVE_SOURCES})
target_link_libraries(bw1_fork_native PRIVATE bw1_decomp_flags)

# --- Platform layer --------------------------------------------------------------------------------
file(GLOB_RECURSE BW1_COMPAT_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/compat/src/*.cpp ${CMAKE_SOURCE_DIR}/compat/src/*.c)
add_library(bw1_compat OBJECT ${BW1_COMPAT_SOURCES})
target_link_libraries(bw1_compat PRIVATE bw1_decomp_flags)
target_compile_definitions(bw1_compat PRIVATE NOMINMAX)
target_sources(bw1_fork_native PRIVATE src/replay_state.cpp)
target_compile_options(bw1_compat PRIVATE -Wall -Wno-unused-function)
if(BW1_UNREAL_BRIDGE)
  target_sources(bw1_compat PRIVATE src/bridge/bridge.cpp src/bridge/camera.cpp src/bridge/effects.cpp
    src/bridge/overlay.cpp src/bridge/scene.cpp src/bridge/world.cpp)
  target_include_directories(bw1_compat PRIVATE compat/src src/bridge)
  target_compile_definitions(bw1_compat PRIVATE BW1_UNREAL_BRIDGE=1)
  if(BW1_BRIDGE_CHECK)
    target_sources(bw1_compat PRIVATE src/bridge/check.cpp)
    target_compile_definitions(bw1_compat PRIVATE BW1_BRIDGE_CHECK=1)
  endif()
  # They include the game's headers, which need the min and max macros.
  set_source_files_properties(src/bridge/camera.cpp src/bridge/check.cpp src/bridge/effects.cpp src/bridge/overlay.cpp
    src/bridge/scene.cpp src/bridge/world.cpp PROPERTIES COMPILE_DEFINITIONS "_GOLD;_GOLD_" COMPILE_OPTIONS -UNOMINMAX)
endif()
# Do not let Clang turn the UTF-16 length loop into a call to the host
# wcslen, which reads UTF-32 on macOS and underallocates game text.
set_source_files_properties(compat/src/crt_wchar.cpp PROPERTIES COMPILE_OPTIONS -fno-builtin-wcslen)
# Per-pixel loops run every frame (the sky reads the Z buffer), so they stay fast in Debug builds too.
set_source_files_properties(${CMAKE_SOURCE_DIR}/compat/src/ddraw_zconv.cpp PROPERTIES COMPILE_OPTIONS -O2)

set(BW1_DEFAULT_GAME_DIR "" CACHE PATH "Black & White install used when BW1_GAME_DIR is not set")
add_library(bw1_main OBJECT src/main.cpp)
target_link_libraries(bw1_main PRIVATE SDL3::SDL3)
if(BW1_DEFAULT_GAME_DIR)
  target_compile_definitions(bw1_main PRIVATE BW1_DEFAULT_GAME_DIR="${BW1_DEFAULT_GAME_DIR}")
endif()

# The game ships LHAudio, LHLog and LHMultiplayer as DLLs, each with its own copies of shared code
# (LHFile, GameSpy, ...). Each is compiled with hidden visibility and prelinked into one object, so
# only its dllexport symbols are visible to the rest of the game, as with the real DLLs.
set(BW1_DLL_MODULES LHAudio LHLog LHMultiplayer)
set(BW1_ALL_OBJECTS $<TARGET_OBJECTS:bw1_main> $<TARGET_OBJECTS:bw1_compat> $<TARGET_OBJECTS:bw1_fork_native>)
foreach(lib ${BW1_UNIT_LIBS})
  if(lib IN_LIST BW1_DLL_MODULES)
    target_compile_options(bw1_${lib} PRIVATE -fvisibility=hidden)
    set(module_object ${CMAKE_BINARY_DIR}/modules/${lib}.o)
    add_custom_command(
      OUTPUT ${module_object}
      COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/modules
      COMMAND ld -r -arch arm64 -o ${module_object} $<TARGET_OBJECTS:bw1_${lib}>
      DEPENDS $<TARGET_OBJECTS:bw1_${lib}>
      COMMAND_EXPAND_LISTS
      COMMENT "Prelinking the ${lib} module")
    set_source_files_properties(${module_object} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    list(APPEND BW1_ALL_OBJECTS ${module_object})
  else()
    list(APPEND BW1_ALL_OBJECTS $<TARGET_OBJECTS:bw1_${lib}>)
  endif()
endforeach()
set(BW1_LINK_LIBS SDL3::SDL3 ZLIB::ZLIB "-framework CoreFoundation")

# Bink movies are optional for interactive builds, but affect the presentation
# count (and thus the meaning of recorded input) in frame comparisons.
option(BW1_MOVIES "Decode installed Bink movies when FFmpeg is available" ON)
if(BW1_MOVIES)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(FFMPEG QUIET IMPORTED_TARGET libavformat libavcodec libavutil)
  endif()
  if(TARGET PkgConfig::FFMPEG)
    set_source_files_properties(compat/src/bink.cpp PROPERTIES
      COMPILE_DEFINITIONS BW1_FFMPEG=1 INCLUDE_DIRECTORIES "${FFMPEG_INCLUDE_DIRS}")
    list(APPEND BW1_LINK_LIBS PkgConfig::FFMPEG)
  else()
    message(WARNING "FFmpeg development libraries missing. Movies will be skipped, affecting replay timing.")
  endif()
endif()

# --- Link, stage 1: find what is missing -----------------------------------------------------------
# The probe links with undefined symbols allowed; whatever it leaves undefined becomes a trap stub.
add_executable(bw1_probe ${BW1_ALL_OBJECTS})
target_link_libraries(bw1_probe PRIVATE ${BW1_LINK_LIBS})
target_link_options(bw1_probe PRIVATE -Wl,-undefined,dynamic_lookup -Wl,-w)

set(BW1_GEN_DIR ${CMAKE_BINARY_DIR}/generated)

# Vtables of classes whose key function is not decompiled yet. Itanium emits a vtable only in the unit
# defining the class's key function, so without this the vtable would be missing altogether. The
# generated unit defines those key functions as traps (the generator reads the probe, so it must not
# include this unit) and the compiler then emits the vtables, typeinfo and VTTs.
set(BW1_VTABLE_KEYS_SRC ${BW1_GEN_DIR}/vtable_keys.cpp)
add_custom_command(
  OUTPUT ${BW1_VTABLE_KEYS_SRC} ${BW1_GEN_DIR}/vtable-keys.txt
  COMMAND ${CMAKE_COMMAND} -E make_directory ${BW1_GEN_DIR}
  COMMAND ${CMAKE_COMMAND} -E env BW1_DECOMP_DIR=${BW1_DECOMP_DIR} ${BW1_PYTHON} ${CMAKE_SOURCE_DIR}/tools/gen_vtable_keys.py $<TARGET_FILE:bw1_probe>
          --version ${BW1_VERSION} --out-dir ${BW1_GEN_DIR} --source ${BW1_VTABLE_KEYS_SRC}
          --compile-commands ${CMAKE_BINARY_DIR}/compile_commands.json
  DEPENDS bw1_probe ${CMAKE_SOURCE_DIR}/tools/gen_vtable_keys.py ${CMAKE_SOURCE_DIR}/tools/gen_trap_stubs.py
  COMMENT "Generating trapping key functions for missing vtables")
add_library(bw1_vtable_keys OBJECT ${BW1_VTABLE_KEYS_SRC})
target_link_libraries(bw1_vtable_keys PRIVATE bw1_decomp_flags)
# Same flags as the Black units: their precompiled header, release defines and extra include directories.
set_source_files_properties(${BW1_VTABLE_KEYS_SRC} PROPERTIES GENERATED TRUE
  COMPILE_DEFINITIONS "_GOLD;_GOLD_"
  INCLUDE_DIRECTORIES "${BW1_DECOMP_DIR}/src/LHALL/Released/Headers;${BW1_DECOMP_DIR}/src/Lionhead/LH3DLib/development"
  COMPILE_OPTIONS "-include;${BW1_DECOMP_DIR}/src/Black/BlackPCH.h")
list(APPEND BW1_ALL_OBJECTS $<TARGET_OBJECTS:bw1_vtable_keys>)

# Stage 1b: the probe again with the vtables in, so that the stubs cover what they reference.
add_executable(bw1_probe_keys ${BW1_ALL_OBJECTS})
target_link_libraries(bw1_probe_keys PRIVATE ${BW1_LINK_LIBS})
target_link_options(bw1_probe_keys PRIVATE -Wl,-undefined,dynamic_lookup -Wl,-w)

add_custom_command(
  OUTPUT ${BW1_GEN_DIR}/trap_stubs.S ${BW1_GEN_DIR}/missing.txt
  COMMAND ${CMAKE_COMMAND} -E make_directory ${BW1_GEN_DIR}
  COMMAND ${CMAKE_COMMAND} -E env BW1_DECOMP_DIR=${BW1_DECOMP_DIR} ${BW1_PYTHON} ${CMAKE_SOURCE_DIR}/tools/gen_trap_stubs.py $<TARGET_FILE:bw1_probe_keys>
          --version ${BW1_VERSION} --out-dir ${BW1_GEN_DIR}
  DEPENDS bw1_probe_keys ${CMAKE_SOURCE_DIR}/tools/gen_trap_stubs.py ${BW1_DECOMP_DIR}/config/${BW1_VERSION}/symbols.txt
  COMMENT "Generating trap stubs for missing symbols")
set_source_files_properties(${BW1_GEN_DIR}/trap_stubs.S PROPERTIES GENERATED TRUE LANGUAGE ASM)

# --- Link, stage 2: the game ------------------------------------------------------------------------
add_executable(bw1 ${BW1_ALL_OBJECTS} ${BW1_GEN_DIR}/trap_stubs.S)
target_link_libraries(bw1 PRIVATE ${BW1_LINK_LIBS})
set_target_properties(bw1 PROPERTIES OUTPUT_NAME blackandwhite)
