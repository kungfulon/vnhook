# cmake -DSRC=<file> -DDST=<file> -P copy_if_missing.cmake
# Installs a default config without clobbering the user's edited copy.
if(NOT EXISTS "${DST}")
  configure_file("${SRC}" "${DST}" COPYONLY)
endif()
