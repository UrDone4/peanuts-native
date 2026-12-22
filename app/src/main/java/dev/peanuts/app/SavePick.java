package dev.peanuts.app;

import java.util.function.Function;

/**
 * The save folder a player picked for a game (Folders, "Save folder" › Pick…), as a start of the game reads it. Folders keeps the pick under the game card's
 * title ID (folder_save_<card ID>); a start opens the application's save (GameActivity: a program pack's pack.tsv application row), whose ID differs for a
 * program of a collection: Super Mario Sunshine (010049900F546002) is program 2 of Super Mario 3D All-Stars (010049900F546000). A start that looked the pick up
 * under the application's ID alone found none there and played the default save while Folders showed the picked one. The card's pick wins; one kept under the
 * application's ID (a start with the "save" extra names it by the ID it was given) is read when the card has none.
 */
final class SavePick {
    private SavePick() {}

    /** The Prefs.folder key of a game's picked save folder */
    static String key(String titleId) { return "save_" + titleId; }

    /** The picked save folder for a start of the card cardId playing the save of saveId, or null; folder reads a Prefs.folder key */
    static String picked(Function<String, String> folder, String cardId, String saveId) {
        String s = cardId == null ? null : folder.apply(key(cardId));
        if (s == null && saveId != null && !saveId.equals(cardId)) s = folder.apply(key(saveId));
        return s;
    }
}
