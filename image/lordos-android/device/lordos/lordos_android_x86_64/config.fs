# lordos-android: modes for the APEX payloads that flatten-apex.py unpacks into <partition>/apex/<name>/
# (docs/ANDROID-IMAGE.md §3.5). The image builder applies fs_config to every file, so without these the
# APEX executables would be packed 0644. Same values as the payload images use for their bin/ directories.

[system/apex/*/bin/*]
mode: 0755
user: AID_ROOT
group: AID_SHELL
caps: 0

[system/apex/*/bin/*/*]
mode: 0755
user: AID_ROOT
group: AID_SHELL
caps: 0

[vendor/apex/*/bin/*]
mode: 0755
user: AID_ROOT
group: AID_SHELL
caps: 0

[vendor/apex/*/bin/*/*]
mode: 0755
user: AID_ROOT
group: AID_SHELL
caps: 0
