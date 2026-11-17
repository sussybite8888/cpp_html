# html_web's fonts (docs/design/browser.md section 8.1): the module has no system fonts, so the font files are preloaded
# into html_web.data. CPP_HTML_WEB_FONTS chooses the set:
#   system  the build machine's own font files named in CPP_HTML_WEB_FONTS_LIST (tools/web/fonts.txt: macOS fonts),
#           preloaded at their own paths. For local development on that machine only: those fonts must not be
#           redistributed, so the dist target (html_web_dist) refuses this set.
#   open    openly licensed fonts, fetched once at configure time into CPP_HTML_WEB_FONTS_CACHE (outside the repository,
#           never committed), checked against the SHA256 pinned below, and preloaded under /fonts with their licences
#           (the licences also go into dist/licenses):
#             serif / standard   Liberation Serif 2.1.5 (Times New Roman metrics)           SIL OFL 1.1
#             sans-serif         Liberation Sans 2.1.5 (Arial / Helvetica metrics)           SIL OFL 1.1
#             monospace          DejaVu Sans Mono 2.37 (Menlo is derived from it), Liberation Mono 2.1.5
#                                                                           Bitstream Vera + Arev licence / SIL OFL 1.1
#             wide coverage      DejaVu Sans 2.37 (symbols, Greek, Cyrillic, arrows, maths)  Bitstream Vera + Arev licence
#             system-ui          Inter 4.1 (InterVariable.ttf, a variable font close to SF)  SIL OFL 1.1
#             CJK                Noto Sans JP 2.004 (Noto Sans CJK subset, Japanese)          SIL OFL 1.1
#             emoji              Noto Color Emoji 2.047 (CBDT colour bitmaps)                 SIL OFL 1.1
#           <dir>/aliases.txt names the family each generic and each common macOS family should resolve to (the engine's
#           generic families name macOS fonts; reading the file is a requested change of src/fonts, see the report).
#
# Result: CPP_HTML_WEB_FONT_PRELOADS (a list of "--preload-file <src>@<dst>" link options), CPP_HTML_WEB_FONT_DEPENDS
# (files the link depends on) and, for the open set, CPP_HTML_WEB_FONT_LICENSES (a directory of licence texts).

set(CPP_HTML_WEB_FONTS "system" CACHE STRING
    "Fonts preloaded into html_web: system (this machine's files, never to be redistributed) or open (fetched, openly licensed)")
set_property(CACHE CPP_HTML_WEB_FONTS PROPERTY STRINGS system open)
if(NOT CPP_HTML_WEB_FONTS MATCHES "^(system|open)$")
  message(FATAL_ERROR "CPP_HTML_WEB_FONTS is system or open, not '${CPP_HTML_WEB_FONTS}'")
endif()
if(DEFINED CPP_HTML_WEB_DEPS_CACHE)
  set(_fonts_cache_default "${CPP_HTML_WEB_DEPS_CACHE}/fonts")
else()
  set(_fonts_cache_default "$ENV{HOME}/.cache/cpp_html/web-deps/fonts")
endif()
set(CPP_HTML_WEB_FONTS_CACHE "${_fonts_cache_default}" CACHE PATH "Download cache for html_web's open fonts; outside the repository")

set(CPP_HTML_WEB_FONT_PRELOADS "")
set(CPP_HTML_WEB_FONT_DEPENDS "")
set(CPP_HTML_WEB_FONT_LICENSES "")

if(CPP_HTML_WEB_FONTS STREQUAL "system")
  # The build machine's files, each at its own path, where FontDatabase looks natively. ("SHELL:" keeps CMake from
  # merging the repeated --preload-file options into one.)
  set(CPP_HTML_WEB_FONTS_LIST "${CMAKE_SOURCE_DIR}/tools/web/fonts.txt" CACHE FILEPATH
      "Font files of the build machine preloaded into html_web (CPP_HTML_WEB_FONTS=system), one absolute path per line")
  if(EXISTS "${CPP_HTML_WEB_FONTS_LIST}")
    file(STRINGS "${CPP_HTML_WEB_FONTS_LIST}" _font_lines ENCODING UTF-8)
    list(APPEND CPP_HTML_WEB_FONT_DEPENDS "${CPP_HTML_WEB_FONTS_LIST}")
    set(_fonts_missing "")
    foreach(_line ${_font_lines})
      string(STRIP "${_line}" _font)
      if(_font STREQUAL "" OR _font MATCHES "^#")
        continue()
      endif()
      if(EXISTS "${_font}")
        string(REPLACE "@" "@@" _escaped "${_font}")
        list(APPEND CPP_HTML_WEB_FONT_PRELOADS "SHELL:--preload-file \"${_escaped}@${_escaped}\"")
      else()
        list(APPEND _fonts_missing "${_font}")
      endif()
    endforeach()
    if(_fonts_missing)
      message(STATUS "html_web: fonts not on this machine, left out: ${_fonts_missing}")
    endif()
  endif()
  return()
endif()

# --- open -----------------------------------------------------------------------------------------------------------------
# name | version | URL | SHA256 | licence | files (archive member or "." for the downloaded file itself, then "=" and the
# installed name; "license:" marks a licence text)
set(_open_fonts
  "Liberation|2.1.5|https://github.com/liberationfonts/liberation-fonts/files/7261482/liberation-fonts-ttf-2.1.5.tar.gz|7191c669bf38899f73a2094ed00f7b800553364f90e2637010a69c0e268f25d0|SIL Open Font License 1.1|liberation-fonts-ttf-2.1.5/LiberationSerif-Regular.ttf,liberation-fonts-ttf-2.1.5/LiberationSerif-Bold.ttf,liberation-fonts-ttf-2.1.5/LiberationSerif-Italic.ttf,liberation-fonts-ttf-2.1.5/LiberationSerif-BoldItalic.ttf,liberation-fonts-ttf-2.1.5/LiberationSans-Regular.ttf,liberation-fonts-ttf-2.1.5/LiberationSans-Bold.ttf,liberation-fonts-ttf-2.1.5/LiberationSans-Italic.ttf,liberation-fonts-ttf-2.1.5/LiberationSans-BoldItalic.ttf,liberation-fonts-ttf-2.1.5/LiberationMono-Regular.ttf,liberation-fonts-ttf-2.1.5/LiberationMono-Bold.ttf,liberation-fonts-ttf-2.1.5/LiberationMono-Italic.ttf,liberation-fonts-ttf-2.1.5/LiberationMono-BoldItalic.ttf,license:liberation-fonts-ttf-2.1.5/LICENSE=Liberation-LICENSE.txt"
  "DejaVu|2.37|https://github.com/dejavu-fonts/dejavu-fonts/releases/download/version_2_37/dejavu-fonts-ttf-2.37.tar.bz2|fa9ca4d13871dd122f61258a80d01751d603b4d3ee14095d65453b4e846e17d7|Bitstream Vera Fonts licence with the Arev Fonts licence (DejaVu changes: public domain)|dejavu-fonts-ttf-2.37/ttf/DejaVuSansMono.ttf,dejavu-fonts-ttf-2.37/ttf/DejaVuSansMono-Bold.ttf,dejavu-fonts-ttf-2.37/ttf/DejaVuSansMono-Oblique.ttf,dejavu-fonts-ttf-2.37/ttf/DejaVuSansMono-BoldOblique.ttf,dejavu-fonts-ttf-2.37/ttf/DejaVuSans.ttf,dejavu-fonts-ttf-2.37/ttf/DejaVuSans-Bold.ttf,license:dejavu-fonts-ttf-2.37/LICENSE=DejaVu-LICENSE.txt"
  "Inter|4.1|https://github.com/rsms/inter/raw/v4.1/docs/font-files/InterVariable.ttf|4989b125924991b90d05b2d16e0e388c48f7d5bb8b30539bbf9c755278d0ccaf|SIL Open Font License 1.1|.=InterVariable.ttf"
  "Inter licence|4.1|https://github.com/rsms/inter/raw/v4.1/LICENSE.txt|262481e844521b326f5ecd053e59b98c8b2da78c8ee1bdbb6e8174305e54935a||license:.=Inter-LICENSE.txt"
  "Noto Sans JP|2.004|https://github.com/notofonts/noto-cjk/raw/Sans2.004/Sans/SubsetOTF/JP/NotoSansJP-Regular.otf|dff723ba59d57d136764a04b9b2d03205544f7cd785a711442d6d2d085ac5073|SIL Open Font License 1.1|.=NotoSansJP-Regular.otf"
  "Noto Sans CJK licence|2.004|https://github.com/notofonts/noto-cjk/raw/Sans2.004/LICENSE|6a73f9541c2de74158c0e7cf6b0a58ef774f5a780bf191f2d7ec9cc53efe2bf2||license:.=NotoSansCJK-LICENSE.txt"
  "Noto Color Emoji|2.047|https://github.com/googlefonts/noto-emoji/raw/v2.047/fonts/NotoColorEmoji.ttf|39ee3c587e10e89669b9ff32703261d10d5f9c4dd5ad147b6b5a1c5200591817|SIL Open Font License 1.1|.=NotoColorEmoji.ttf"
  "Noto Color Emoji licence|2.047|https://github.com/googlefonts/noto-emoji/raw/v2.047/fonts/LICENSE|6a73f9541c2de74158c0e7cf6b0a58ef774f5a780bf191f2d7ec9cc53efe2bf2||license:.=NotoColorEmoji-LICENSE.txt")

set(_open_root "${CMAKE_BINARY_DIR}/web-fonts/open")
set(_open_fonts_dir "${_open_root}/fonts")
set(_open_licenses_dir "${_open_root}/licenses")
set(_manifest "Openly licensed fonts in html_web.data (CPP_HTML_WEB_FONTS=open, cmake/WebFonts.cmake)\n\n")
file(MAKE_DIRECTORY "${_open_fonts_dir}" "${_open_licenses_dir}" "${CPP_HTML_WEB_FONTS_CACHE}")
foreach(_entry ${_open_fonts})
  string(REPLACE "|" ";" _fields "${_entry}")
  list(GET _fields 0 _name)
  list(GET _fields 1 _version)
  list(GET _fields 2 _url)
  list(GET _fields 3 _sha)
  list(GET _fields 4 _licence)
  list(GET _fields 5 _members)
  string(REGEX REPLACE "^.*/" "" _file "${_url}")
  set(_download "${CPP_HTML_WEB_FONTS_CACHE}/${_sha}-${_file}")
  set(_have "")
  if(EXISTS "${_download}")
    file(SHA256 "${_download}" _have)
  endif()
  if(NOT _have STREQUAL _sha)
    message(STATUS "html_web: fetching ${_name} ${_version} into ${CPP_HTML_WEB_FONTS_CACHE}")
    file(DOWNLOAD "${_url}" "${_download}.part" EXPECTED_HASH SHA256=${_sha} TLS_VERIFY ON STATUS _status)
    list(GET _status 0 _code)
    if(NOT _code EQUAL 0)
      file(REMOVE "${_download}.part")
      message(FATAL_ERROR "html_web: could not fetch ${_url}: ${_status}")
    endif()
    file(RENAME "${_download}.part" "${_download}")
  endif()
  string(REPLACE "," ";" _members "${_members}")
  set(_extracted "")
  if(_file MATCHES "\\.(tar\\.gz|tar\\.bz2|tgz|zip)$")
    set(_extracted "${_open_root}/extract/${_sha}")
    if(NOT EXISTS "${_extracted}")
      set(_patterns "")
      foreach(_m ${_members})
        string(REGEX REPLACE "^license:" "" _m "${_m}")
        string(REGEX REPLACE "=.*$" "" _m "${_m}")
        list(APPEND _patterns "${_m}")
      endforeach()
      file(ARCHIVE_EXTRACT INPUT "${_download}" DESTINATION "${_extracted}.part" PATTERNS ${_patterns})
      file(RENAME "${_extracted}.part" "${_extracted}")
    endif()
  endif()
  set(_installed "")
  foreach(_m ${_members})
    set(_dest_dir "${_open_fonts_dir}")
    if(_m MATCHES "^license:")
      string(REGEX REPLACE "^license:" "" _m "${_m}")
      set(_dest_dir "${_open_licenses_dir}")
    endif()
    if(_m MATCHES "=")
      string(REGEX REPLACE "=.*$" "" _src "${_m}")
      string(REGEX REPLACE "^.*=" "" _dst "${_m}")
    else()
      set(_src "${_m}")
      get_filename_component(_dst "${_m}" NAME)
    endif()
    if(_src STREQUAL ".")
      set(_src_path "${_download}")
    else()
      set(_src_path "${_extracted}/${_src}")
    endif()
    if(NOT EXISTS "${_src_path}")
      message(FATAL_ERROR "html_web: ${_name} ${_version} has no ${_src}")
    endif()
    configure_file("${_src_path}" "${_dest_dir}/${_dst}" COPYONLY)
    list(APPEND _installed "${_dst}")
  endforeach()
  if(NOT _licence STREQUAL "")
    string(REPLACE ";" ", " _list "${_installed}")
    string(APPEND _manifest "${_name} ${_version}: ${_licence}\n  ${_url}\n  SHA256 ${_sha}\n  ${_list}\n\n")
  endif()
endforeach()
string(APPEND _manifest "Licence texts: Liberation-LICENSE.txt, DejaVu-LICENSE.txt, Inter-LICENSE.txt, NotoSansCJK-LICENSE.txt, "
                        "NotoColorEmoji-LICENSE.txt.\n")
# (file(CONFIGURE) rewrites a file only when its text changed, so a reconfigure does not relink html_web.)
file(CONFIGURE OUTPUT "${_open_licenses_dir}/FONTS.txt" CONTENT "${_manifest}" @ONLY)
# The families the generic families and the common macOS families resolve to with this set (read by FontDatabase once
# it supports /fonts/aliases.txt; see docs/design/browser.md section 8.1).
file(CONFIGURE OUTPUT "${_open_fonts_dir}/aliases.txt" @ONLY CONTENT
"# family or generic = installed family (html_web, CPP_HTML_WEB_FONTS=open)
-webkit-standard = Liberation Serif
serif = Liberation Serif
sans-serif = Liberation Sans
monospace = DejaVu Sans Mono
system-ui = Inter Variable
emoji = Noto Color Emoji
Times = Liberation Serif
Times New Roman = Liberation Serif
Georgia = Liberation Serif
Helvetica = Liberation Sans
Helvetica Neue = Liberation Sans
Arial = Liberation Sans
Verdana = DejaVu Sans
Lucida Grande = DejaVu Sans
Courier = Liberation Mono
Courier New = Liberation Mono
Menlo = DejaVu Sans Mono
Monaco = DejaVu Sans Mono
Apple Color Emoji = Noto Color Emoji
Hiragino Sans = Noto Sans JP
Hiragino Kaku Gothic ProN = Noto Sans JP
")
configure_file("${_open_licenses_dir}/FONTS.txt" "${_open_fonts_dir}/FONTS.txt" COPYONLY)
foreach(_l Liberation DejaVu Inter NotoSansCJK NotoColorEmoji)
  configure_file("${_open_licenses_dir}/${_l}-LICENSE.txt" "${_open_fonts_dir}/${_l}-LICENSE.txt" COPYONLY)
endforeach()
list(APPEND CPP_HTML_WEB_FONT_PRELOADS "SHELL:--preload-file \"${_open_fonts_dir}@/fonts\"")
file(GLOB CPP_HTML_WEB_FONT_DEPENDS "${_open_fonts_dir}/*")
set(CPP_HTML_WEB_FONT_LICENSES "${_open_licenses_dir}")
