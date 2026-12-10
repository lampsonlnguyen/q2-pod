# Native Photos replacement

The Library Photos row uses the `.qphotos` C service when the installed manifest contains `nativephotos=1`, is not a game, and the launcher and executable exist. Its menus run through the existing Q2SPOT/1 native card-app renderer (the same path as Mixtape). The replacement scans the whole SD card, even without a Photos folder. Its redundant Apps row is hidden on this fork. If the upgraded service isn't installed, the original built-in Photos row and implementation still work when its folder exists. No reserved cache is renamed or deleted.

This is a staged integration branch, not an upstream firmware change. Test installation, removal, app update, Back/Return, Home Split Library, native settings, and media playback coexistence before removing the old implementation permanently.
