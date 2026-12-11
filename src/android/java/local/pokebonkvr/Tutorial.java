package local.pokebonkvr;

/** The words of the first-run setup guide. Steps 0 and 2 wait for the player to move a hand; the rest wait for Next. */
final class Tutorial {
    private Tutorial() {}

    static final class Step {
        final String title, body;
        final int row;       // which setting this step is about (the settings panel's row), or -1
        final boolean wait;  // waits for the player to grab / put back the Poke Ball instead of a Next button

        Step(String title, String body, int row, boolean wait) {
            this.title = title;
            this.body = body;
            this.row = row;
            this.wait = wait;
        }
    }

    static final int GRAB = 0, POINTER = 1, PUT_BACK = 2, MAP = 3, FIRST_SETTING = 4;

    static final Step[] STEPS = {
        new Step("Welcome to PokeBonk VR",
                "Game by CHARCHER. VR port by NICEGUY.\n\nLet's get you set up. On your right there is a glowing red Poke Ball. "
                + "Just reach your hand into it and you will grab it.", -1, true),
        new Step("That is your pointer",
                "You are holding the Poke Ball, and the red laser is your pointer. Aim it at the green Next button and squeeze "
                + "the trigger (or press A / X) to click.", -1, false),
        new Step("Let go with a wave",
                "To put the ball down, sweep your hand back into the same zone, or into the blue controllers zone beside it. "
                + "Your controllers come back in your hands.\n\nDo that now, then reach in and grab the ball again.", -1, true),
        new Step("Your controls", "", -1, false),
        new Step("Resolution",
                "How big and how wide the screen is. Wider pictures make a larger, more curved screen but ask more of the headset. "
                + "Use the arrows to try one.", 0, false),
        new Step("Game sharpness",
                "How crisp the game is drawn. Auto keeps it smooth; higher is sharper but heavier.", 1, false),
        new Step("Interface size",
                "Makes the game's menus and text bigger or smaller.", 2, false),
        new Step("Theme",
                "Dark is easy on the eyes in a headset. Light matches the website.", 3, false),
        new Step("Volume",
                "The headset's media volume. Game music and sounds follow it.", 4, false),
        new Step("Glow",
                "The soft light the screen casts around itself. Turn it down, or off, if it feels too glowy.", 5, false),
        new Step("Brightness",
                "Dim the screen if it feels too bright. 100% is exactly as the game draws it.", 6, false),
        new Step("Contrast",
                "Lower is softer and easier on the eyes. Higher makes darks darker and lights brighter.", 7, false),
        new Step("Room",
                "The scene around your screen. Auto follows the zone you are playing in. You can pick a zone, the main menu "
                + "room, or Off for a plain dark room.", 8, false),
        new Step("Room light",
                "How brightly the room around you is lit: Dim, Normal or Bright.", 9, false),
        new Step("Pointer ball",
                "Your pointer ball upgrades the longer you play: new balls unlock as your hours in the app add up, all the way "
                + "to the Master Ball. Use the arrows to pick one you have unlocked.", 10, false),
        new Step("Screen has no obstructions",
                "Ticked (the default), your hands and laser stay behind the screen. Untick it to see your hands and laser "
                + "in front of the screen too.", 11, false),
        new Step("You are ready to bonk!",
                "That is everything. Open the menu on your right any time to change settings, recenter, or run this guide "
                + "again.\n\nPut the Poke Ball back to play with your controllers.", -1, false),
    };
}
