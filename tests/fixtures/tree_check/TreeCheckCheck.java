package com.android.externalstorage;

import java.io.File;
import java.nio.file.Files;
import java.util.Locale;

/**
 * Checks ThimsyTreeCheck.contains on a scratch folder (argument 1) and prints
 * "TreeCheckCheck: all passed", or a FAIL line for each case that does not hold.
 */
public final class TreeCheckCheck {
    private static int sFailed;

    private static void expect(boolean want, boolean got, String what) {
        if (want != got) {
            sFailed++;
            System.out.println("FAIL: " + what + ": expected " + want + ", got " + got);
        }
    }

    private static void expect(int want, int got, String what) {
        if (want != got) {
            sFailed++;
            System.out.println("FAIL: " + what + ": expected " + want + ", got " + got);
        }
    }

    public static void main(String[] args) throws Exception {
        final File tmp = new File(args[0]).getCanonicalFile();
        final File roms = new File(tmp, "Roms");
        final File gc = new File(roms, "GameCube");
        final File wii = new File(roms, "Wii");
        final File game = new File(gc, "F-Zero GX (USA).rvz");
        final File nested = new File(gc, "Twin Snakes/Disc 1.rvz");
        if (!nested.getParentFile().mkdirs() || !wii.mkdirs() || !game.createNewFile()
                || !nested.createNewFile() || !new File(wii, "G.rvz").createNewFile()) {
            throw new IllegalStateException("could not make the scratch folders in " + tmp);
        }

        // Spelled alike: as FileUtils.contains.
        expect(true, ThimsyTreeCheck.contains(gc, game), "a game in its folder");
        expect(true, ThimsyTreeCheck.contains(gc, nested), "a game in a folder of its folder");
        expect(true, ThimsyTreeCheck.contains(gc, gc), "the folder itself");
        expect(false, ThimsyTreeCheck.contains(gc, new File(wii, "G.rvz")), "a game in another folder");
        expect(false, ThimsyTreeCheck.contains(gc, roms), "the folder above");
        expect(false, ThimsyTreeCheck.contains(new File(roms, "Game"), game),
                "a folder whose name starts the game's folder's name");
        expect(false, ThimsyTreeCheck.contains(null, game), "no folder");
        expect(false, ThimsyTreeCheck.contains(gc, null), "no game");

        // The same folder under another name (a link stands in for the card's other spelling
        // here): the folders are the same file, so the game is in it.
        final File other = new File(tmp, "ROMs");
        Files.createSymbolicLink(other.toPath(), roms.toPath());
        final File gcOther = new File(other, "GameCube");
        expect(true, ThimsyTreeCheck.contains(gcOther, game), "the folder spelled otherwise");
        expect(true, ThimsyTreeCheck.contains(gcOther, nested), "a folder in it, spelled otherwise");
        expect(false, ThimsyTreeCheck.contains(new File(other, "Wii"), game),
                "another folder spelled otherwise");
        expect(false, ThimsyTreeCheck.contains(new File(other, "Missing"), game),
                "a folder that is not there");

        // The Cube's card as the provider sees it: names that differ only in case are one file.
        final ThimsyTreeCheck.FileKeys caseless = f -> f.getPath().toLowerCase(Locale.ROOT);
        final File card = new File("/storage/00000000-0000-0000-0000-000000000001");
        expect(true, ThimsyTreeCheck.contains(new File(card, "ROMs/gamecube"),
                new File(card, "Roms/GameCube/F-Zero GX (USA).rvz"), caseless),
                "the owner's game (test 44): ROMs/gamecube and Roms/GameCube");
        expect(false, ThimsyTreeCheck.contains(new File(card, "ROMs/gamecube"),
                new File(card, "Roms/Wii/F-Zero GX (USA).rvz"), caseless), "another folder, caseless");
        expect(false, ThimsyTreeCheck.contains(new File(card, "ROMs/gamecube"),
                new File(card, "Roms"), caseless), "the folder above, caseless");
        // A folder whose identity can't be read: the text alone.
        final ThimsyTreeCheck.FileKeys none = f -> null;
        expect(false, ThimsyTreeCheck.contains(new File(card, "ROMs/gamecube"),
                new File(card, "Roms/GameCube/G.rvz"), none), "no identities, spelled otherwise");
        expect(true, ThimsyTreeCheck.contains(new File(card, "Roms/GameCube"),
                new File(card, "Roms/GameCube/G.rvz"), none), "no identities, spelled alike");

        // The walk stops at the folder's own depth: nothing above the card's ROMs folder is read
        // (no stat of /storage, /mnt or /), and an escape costs no more than that.
        final java.util.List<String> asked = new java.util.ArrayList<>();
        final ThimsyTreeCheck.FileKeys recording = f -> {
            asked.add(f.getPath());
            return caseless.keyOf(f);
        };
        final File gcCard = new File(card, "ROMs/gamecube");
        expect(false, ThimsyTreeCheck.contains(gcCard, new File(card, "Roms/Wii/sub/G.rvz"), recording),
                "an escape, walked");
        expect(true, asked.equals(java.util.Arrays.asList(gcCard.getPath(),
                card.getPath() + "/Roms/Wii/sub/G.rvz", card.getPath() + "/Roms/Wii/sub",
                card.getPath() + "/Roms/Wii")), "the walk read only down to the folder's depth: " + asked);
        asked.clear();
        expect(false, ThimsyTreeCheck.contains(gcCard, new File(card, "Roms"), recording),
                "the folder above, walked");
        expect(true, asked.equals(java.util.Collections.singletonList(gcCard.getPath())),
                "a file above the folder's depth is not read: " + asked);
        expect(0, ThimsyTreeCheck.depth("/"), "depth of /");
        expect(2, ThimsyTreeCheck.depth("/a/b"), "depth of /a/b");
        expect(2, ThimsyTreeCheck.depth("/a/b/"), "depth of /a/b/");

        // The report (the provider's log): only when the paths differ as text, with the answer.
        final java.util.List<String> reports = new java.util.ArrayList<>();
        final ThimsyTreeCheck.Report report = (d, f, keyRead, in) ->
                reports.add(d + "|" + f + "|" + keyRead + "|" + in);
        expect(true, ThimsyTreeCheck.contains(new File(card, "Roms/GameCube"),
                new File(card, "Roms/GameCube/G.rvz"), caseless, report), "spelled alike, reported");
        expect(0, reports.size(), "no report when the text matches");
        expect(true, ThimsyTreeCheck.contains(gcCard, new File(card, "Roms/GameCube/G.rvz"), caseless,
                report), "spelled otherwise, reported");
        expect(false, ThimsyTreeCheck.contains(gcCard, new File(card, "Roms/Wii/G.rvz"), caseless,
                report), "another folder, reported");
        expect(false, ThimsyTreeCheck.contains(gcCard, new File(card, "Roms/GameCube/G.rvz"), none,
                report), "no identity, reported");
        expect(true, reports.equals(java.util.Arrays.asList(
                gcCard.getPath() + "|" + card.getPath() + "/Roms/GameCube/G.rvz|true|true",
                gcCard.getPath() + "|" + card.getPath() + "/Roms/Wii/G.rvz|true|false",
                gcCard.getPath() + "|" + card.getPath() + "/Roms/GameCube/G.rvz|false|false")),
                "the reports: " + reports);
        expect(false, ThimsyTreeCheck.contains(null, game, report), "no folder, reported");
        expect(3, reports.size(), "no report without a folder");

        expect(true, ThimsyTreeCheck.containsByText("/a/b", "/a/b"), "text: the same path");
        expect(true, ThimsyTreeCheck.containsByText("/a/b/", "/a/b/c"), "text: a trailing slash");
        expect(false, ThimsyTreeCheck.containsByText("/a/b", "/a/bc"), "text: a longer name");

        System.out.println(sFailed == 0 ? "TreeCheckCheck: all passed" : sFailed + " failed");
    }
}
