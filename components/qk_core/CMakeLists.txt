# Logica portabile della Capsule: nessuna dipendenza da ESP-IDF, così le stesse sorgenti si
# compilano anche sul PC per le prove (vedi test/host).
idf_component_register(
    SRCS
        "src/alerts.cpp"
        "src/battery.cpp"
        "src/config.cpp"
        "src/dsp.cpp"
        "src/fsutil.cpp"
        "src/gesture.cpp"
        "src/json.cpp"
        "src/link_commands.cpp"
        "src/link_frame.cpp"
        "src/link_session.cpp"
        "src/note.cpp"
        "src/policy.cpp"
        "src/signals.cpp"
        "src/timeutil.cpp"
        "src/util.cpp"
        "src/uuid.cpp"
        "src/wav.cpp"
    INCLUDE_DIRS "include"
    REQUIRES cjson)
