#=============================================================================
#  MusE
#  Linux Music Editor
#  $Id:$
#
#  Copyright (C) 1999-2011 by Werner Schweer and others
#
#  This program is free software; you can redistribute it and/or modify
#  it under the terms of the GNU General Public License
#  as published by the Free Software Foundation; either version 2
#  of the License, or (at your option) any later version.
#
#  This program is distributed in the hope that it will be useful,
#  but WITHOUT ANY WARRANTY; without even the implied warranty of
#  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
#  GNU General Public License for more details.
#
#  You should have received a copy of the GNU General Public License
#  along with this program; if not, write to the
#  Free Software Foundation, Inc.,
#  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
#=============================================================================

##
## List of source files to compile
##
file (GLOB plugin_scan_source_files
      muse_plugin_scan.cpp
      )

##
## Define target
##
add_executable ( muse_plugin_scan
      ${plugin_scan_source_files}
      )

target_link_libraries(muse_plugin_scan
      plugin_scan_module
      plugin_cache_writer_module
      dl
      ${QT_LIBRARIES}
      )

set_target_properties( muse_plugin_scan
      PROPERTIES OUTPUT_NAME muse5_plugin_scan
      )

##
## Install location
##
install(TARGETS muse_plugin_scan
      DESTINATION ${CMAKE_INSTALL_PREFIX}/bin
      )
