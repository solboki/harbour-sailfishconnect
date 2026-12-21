# Small program that prints the contacts of the phone as JSON.
#
# The contacts database is only readable by the "privileged" group. Rather
# than giving that group to the whole application, which talks to the network,
# the package gives it to this program alone (setgid, see the spec file). It is
# plain C on purpose: no plugin, no configuration, nothing a caller can steer.
find_package(PkgConfig REQUIRED)
pkg_check_modules(SQLITE3 REQUIRED sqlite3)

add_executable(sailfishconnect-contacts-helper contacts-helper.c)
target_include_directories(sailfishconnect-contacts-helper PRIVATE ${SQLITE3_INCLUDE_DIRS})
target_link_libraries(sailfishconnect-contacts-helper PRIVATE ${SQLITE3_LIBRARIES})

install(TARGETS sailfishconnect-contacts-helper
        RUNTIME DESTINATION ${CONTACTS_HELPER_DIR})
