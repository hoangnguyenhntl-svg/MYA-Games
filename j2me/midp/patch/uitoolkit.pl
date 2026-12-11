# MIDPath finds a game's pictures through the MIDlet class, but stores that class only AFTER
# Class.forName() has run the game's static initialisers: a game that loads pictures there
# (Ninja School: its fonts) got a NullPointerException for every one of them. Fall back to our
# own class: everything is on the boot class path, absolute names resolve from any class.
undef $/; $_ = <STDIN>;
s/\t\tInputStream is = BaseMIDletSuiteLauncher\.getResourceAsStream\(name\);/\t\tInputStream is = null;\n\t\ttry {\n\t\t\tis = BaseMIDletSuiteLauncher.getResourceAsStream(name);\n\t\t} catch (RuntimeException e) {\n\t\t\tis = null;   \/\/ MYA Games: the MIDlet class is not known yet\n\t\t}\n\t\tif (is == null)\n\t\t\tis = getClass().getResourceAsStream(name.startsWith("\/") ? name : "\/" + name);/ or die "UIToolkit.createImage not found\n";
print;
