kdeconnect_add_plugin(
    sailfishconnect_sms
    JSON sailfishconnect_sms.json
    SOURCES smsplugin.cpp)

find_package(Qt5 REQUIRED COMPONENTS Sql)

target_link_libraries(sailfishconnect_sms
PRIVATE
    kdeconnectcore
    KF5::I18n
    Qt5::Sql
    Qt5::Gui
    Qt5::DBus
)
