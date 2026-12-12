# Canvas.getGameAction(keyCode) threw IllegalArgumentException for every key that is not a game
# key. Real phones answer 0 ("no game action"), and games rely on it: Avatar calls it for its
# whole key table while starting and died there. (Runs after the number-pad patch.)
undef $/; $_ = <STDIN>;
s/(return Canvas\.FIRE;\s*else\s*)return -1;/$1return 0;   \/\/ MYA Games: unknown key = no game action/ or die "getGameAction fallback not found\n";
print;
