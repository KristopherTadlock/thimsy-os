package org.thimsy.androidgames;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Arrays;
import java.util.Comparator;
import java.util.stream.Stream;

/**
 * Runs Art on folders made for it: which folder a game's icon goes to, and which pictures stay.
 * Usage: ArtCheck WORK_FOLDER (tests/unit/test_android_games.py). Exits 1 on the first failure.
 */
public final class ArtCheck {
    private static final String GAME = "Dungeons & Dragons";   // a name as fileName leaves it
    private static final long HOUR = 3600_000L;

    private static File work;
    private static File internal;   // /storage/emulated/0/ES-DE/downloaded_media
    private static File card;       // /storage/<card id>
    private static int icons;       // icons drawn

    public static void main(String[] args) throws IOException {
        work = new File(args[0]);
        writesToTheCardsFolder();
        followsNanosOrder();
        mapsTheFoldersNanoOpensDirectly();
        keepsAPictureOfEveryType();
        aPictureInEitherFolderCounts();
        writesToTheDefaultFolderWithAChosenOne();
        writesOnlyTheFolderWithoutAPicture();
        noMiximageBeforeAPictureEsDeShowsAfterIt();
        aCoverSavedWhileTheIconIsDrawnStays();
        aFailedWriteLeavesWhatWasThere();
        anUpdatedGameGetsItsNewIcon();
        knowsAnOlderBuildsIcon();
        clearsTheOldFolder();
        aCardThatIsOutIsLeftAlone();
        deletesOnlyItsOwn();
        marksTheFirstTestBuildsArt();
        sweepsTheIconsOfGamesThatAreGone();
        clearsWhatAnInterruptedWriteLeft();
        System.out.println("ArtCheck: all passed");
    }

    private static void writesToTheCardsFolder() throws IOException {
        reset();
        Art art = store();
        check(art.update(GAME, now(), ArtCheck::draw), "written");
        for (String folder : Art.FOLDERS) {
            check(Art.isOurs(in(storeMedia(), folder, ".png")), "an icon in the card's " + folder);
            check(!in(internal, folder, ".png").exists(), "none in the internal " + folder);
        }
        check(icons == 1, "the icon is drawn once for both folders");
        icons = 0;
        check(art.update(GAME, now() - HOUR, ArtCheck::draw) && icons == 0, "an icon that is there is not drawn again");
    }

    private static void followsNanosOrder() throws IOException {
        reset();
        File chosen = new File(work, "chosen");
        mkdirs(chosen);
        check(media(card + "/ES-DE//", chosen.getPath()).equals(storeMedia()), "the ES-DE folder before the chosen one");
        check(media("", chosen + "/").equals(internal), "the default folder with a chosen one, which Nano reads too");
        check(media("", "").equals(internal), "the default folder");
        check(media("-", "/").equals(internal), "a value that is no folder is not used");
        check(new Art("", "").media.getPath().replace('\\', '/').equals("/storage/emulated/0/ES-DE/downloaded_media"),
                "the default folder's path");
        check(new Art("", "", internal).update(GAME, now(), ArtCheck::draw)
                && in(internal, "covers", ".png").exists(), "the default folder is made when it is missing");
    }

    private static void mapsTheFoldersNanoOpensDirectly() {
        String[][] paths = {{"/mnt/media_rw/12AB-34CD/ES-DE", "/storage/12AB-34CD/ES-DE"},
                {"/data/media/0/ES-DE", "/storage/emulated/0/ES-DE"}, {"/sdcard/ES-DE/", "/storage/emulated/0/ES-DE"}};
        for (String[] p : paths) {
            check(new Art(p[0], "").media.equals(new File(p[1], "downloaded_media")), p[0] + " is " + p[1] + " to an app");
        }
    }

    private static void keepsAPictureOfEveryType() throws IOException {
        for (String type : Art.TYPES) {
            reset();
            for (String folder : Art.FOLDERS) write(in(storeMedia(), folder, type), picture());
            check(store().update(GAME, now() + HOUR, ArtCheck::draw) && icons == 0, "no icon over a " + type);
            for (String folder : Art.FOLDERS) {
                check(Arrays.equals(read(in(storeMedia(), folder, type)), picture()), "the " + type + " as it was");
                check(type.equals(".png") || !in(storeMedia(), folder, ".png").exists(), "no icon beside a " + type);
            }
        }
        // An icon an older version put beside the picture goes: Nano tries .png first.
        reset();
        write(in(storeMedia(), "covers", ".png"), Art.mark(icon()));
        write(in(storeMedia(), "covers", ".jpg"), picture());
        store().update(GAME, 0, ArtCheck::draw);
        check(!in(storeMedia(), "covers", ".png").exists(), "the icon that hid a picture is gone");
        check(in(storeMedia(), "covers", ".jpg").exists(), "the picture it hid stays");
    }

    private static void aPictureInEitherFolderCounts() throws IOException {
        for (boolean inChosen : new boolean[] {true, false}) {
            reset();
            File chosen = new File(work, "chosen");
            mkdirs(chosen);
            write(in(inChosen ? chosen : internal, "miximages", ".jpg"), picture());
            new Art("", chosen.getPath(), internal).update(GAME, now(), ArtCheck::draw);
            check(!in(internal, "miximages", ".png").exists(), "no icon for a game with a picture in either folder");
            check(Art.isOurs(in(internal, "covers", ".png")), "an icon where neither folder has a picture");
        }
        // With an ES-DE folder on the card Nano does not read the internal one: its picture is not shown.
        store().update(GAME, now(), ArtCheck::draw);
        check(in(storeMedia(), "miximages", ".png").exists(), "an icon on the card for a picture Nano does not read");
        check(in(internal, "miximages", ".jpg").exists(), "which stays");
    }

    private static void writesToTheDefaultFolderWithAChosenOne() throws IOException {
        // The chosen folder may be on a card that is out, or not for an app to write.
        reset();
        File chosen = new File(card, "media");
        Art art = new Art("", chosen.getPath(), internal);
        check(art.ready() && art.update(GAME, now(), ArtCheck::draw), "written with the chosen folder missing");
        check(!chosen.exists(), "which is not made");
        for (String folder : Art.FOLDERS) {
            check(Art.isOurs(in(internal, folder, ".png")), "the icon is in the default " + folder);
        }
        // An older version wrote the icon to the chosen folder, which Nano reads first.
        write(in(chosen, "covers", ".png"), Art.mark(icon()));
        write(in(chosen, "miximages", ".png"), Art.mark(icon()));
        art.update(GAME, now() - HOUR, ArtCheck::draw);
        for (String folder : Art.FOLDERS) {
            check(!in(chosen, folder, ".png").exists(), "the icon in the chosen " + folder + " goes");
            check(in(internal, folder, ".png").exists(), "the one in the default folder stays");
        }
        // The card is back, with the user's cover: the icons go.
        write(in(chosen, "covers", ".jpg"), picture());
        art.update(GAME, now() - HOUR, ArtCheck::draw);
        for (String folder : Art.FOLDERS) {
            check(!in(internal, folder, ".png").exists(), "no icon in " + folder + " beside the chosen folder's cover");
        }
        check(Arrays.equals(read(in(chosen, "covers", ".jpg")), picture()), "the cover as it was");
    }

    private static void writesOnlyTheFolderWithoutAPicture() throws IOException {
        reset();
        write(in(storeMedia(), "miximages", ".webp"), picture());
        store().update(GAME, now(), ArtCheck::draw);
        check(!in(storeMedia(), "miximages", ".png").exists(), "no icon in the folder with a picture");
        check(Art.isOurs(in(storeMedia(), "covers", ".png")), "one in the folder without: ES-DE shows it last");
    }

    private static void noMiximageBeforeAPictureEsDeShowsAfterIt() throws IOException {
        for (String shown : new String[] {"covers", "screenshots", "titlescreens"}) {
            reset();
            write(in(storeMedia(), shown, ".jpg"), picture());
            store().update(GAME, now(), ArtCheck::draw);
            check(!in(storeMedia(), "miximages", ".png").exists(), "no icon that hides the picture in " + shown);
            check(in(storeMedia(), "covers", ".png").exists() == !"covers".equals(shown),
                    "an icon in covers hides nothing, and is not beside a cover");
            // One an older version wrote goes; a miximage of the user's stays.
            write(in(storeMedia(), "miximages", ".png"), Art.mark(icon()));
            store().update(GAME, 0, ArtCheck::draw);
            check(!in(storeMedia(), "miximages", ".png").exists(), "the icon that hid the picture in " + shown + " goes");
            write(in(storeMedia(), "miximages", ".png"), picture());
            store().update(GAME, now() + HOUR, ArtCheck::draw);
            check(Arrays.equals(read(in(storeMedia(), "miximages", ".png")), picture()), "the user's miximage stays");
            check(Arrays.equals(read(in(storeMedia(), shown, ".jpg")), picture()), "and the picture in " + shown);
        }
        // Other pictures (a marquee) are not a game's image in ES-DE.
        reset();
        write(in(storeMedia(), "marquees", ".png"), picture());
        store().update(GAME, now(), ArtCheck::draw);
        check(in(storeMedia(), "miximages", ".png").exists(), "an icon for a game with only a marquee");
    }

    private static void aCoverSavedWhileTheIconIsDrawnStays() throws IOException {
        // Nano's scraper saves <name>.png, the icon's own name; the user may add any type.
        for (String type : new String[] {".png", ".jpg"}) {
            for (boolean replaces : new boolean[] {false, true}) {   // an older icon was there
                reset();
                File cover = in(storeMedia(), "covers", type);
                if (replaces) {
                    write(in(storeMedia(), "covers", ".png"), Art.mark(icon()));
                    check(in(storeMedia(), "covers", ".png").setLastModified(now() - HOUR), "an icon from an hour ago");
                }
                check(store().update(GAME, now(), () -> {
                    try {
                        write(cover, picture());
                    } catch (IOException e) {
                        throw new java.io.UncheckedIOException(e);
                    }
                    return draw();
                }), "a cover that came is no failure");
                check(Arrays.equals(read(cover), picture()), "the " + type + " cover saved meanwhile stays");
                check(only(cover), "with no icon or half-written file beside it");
                check(!in(storeMedia(), "miximages", ".png").exists(), "nor one in miximages, which would hide it");
            }
        }
    }

    private static void aFailedWriteLeavesWhatWasThere() throws IOException {
        reset();
        File cover = in(storeMedia(), "covers", ".png");
        byte[] old = Art.mark(picture());
        write(cover, old);
        check(cover.setLastModified(now() - HOUR), "an icon from an hour ago");
        // A folder where the temporary file goes: it can't be written, nor deleted.
        write(new File(temp(cover), "x"), picture());
        check(!store().update(GAME, now(), ArtCheck::draw), "a failed write is reported");
        check(Arrays.equals(read(cover), old), "the icon that was there stays");
        check(Art.isOurs(in(storeMedia(), "miximages", ".png")), "the other folder has its icon");
    }

    private static void anUpdatedGameGetsItsNewIcon() throws IOException {
        reset();
        File cover = in(storeMedia(), "covers", ".png");
        byte[] old = Art.mark(picture());
        write(cover, old);
        check(cover.setLastModified(now() - HOUR), "a file from an hour ago");
        store().update(GAME, now() - 2 * HOUR, ArtCheck::draw);
        check(Arrays.equals(read(cover), old), "the icon of the installed version stays");
        store().update(GAME, now(), ArtCheck::draw);
        check(Arrays.equals(read(cover), Art.mark(icon())), "an updated game's icon is new");
    }

    private static void knowsAnOlderBuildsIcon() throws IOException {
        reset();
        File cover = in(storeMedia(), "covers", ".png");
        write(cover, Art.mark(picture(), "org.gammaosnextimproved.androidgames"));
        check(Art.isOurs(cover), "an icon with the app's old name");
        check(cover.setLastModified(now() - HOUR), "a file from an hour ago");
        store().update(GAME, now(), ArtCheck::draw);
        check(Arrays.equals(read(cover), Art.mark(icon())), "which is replaced like any icon");
        write(cover, Art.mark(picture(), "org.example.other"));
        check(!Art.isOurs(cover), "another program's mark is not ours");
        write(cover, new byte[0]);
        check(!Art.isOurs(cover), "nor is an empty file");
    }

    private static void clearsTheOldFolder() throws IOException {
        reset();
        write(in(internal, "covers", ".png"), Art.mark(icon()));
        write(in(internal, "miximages", ".png"), picture());
        store().update(GAME, now(), ArtCheck::draw);
        check(!in(internal, "covers", ".png").exists(), "the icon in the fixed folder goes once the card has it");
        check(in(internal, "miximages", ".png").exists(), "a picture there stays");
    }

    private static void aCardThatIsOutIsLeftAlone() throws IOException {
        reset();
        Art art = store();
        remove(card);
        write(in(internal, "covers", ".png"), Art.mark(icon()));
        check(!art.ready(), "the card is out");
        check(art.update(GAME, now(), ArtCheck::draw) && icons == 0, "nothing to do, and no failure");
        check(!card.exists(), "no folder made where the card goes");
        check(in(internal, "covers", ".png").exists(), "the icon in the fixed folder stays until the card has one");
        // A card without the ES-DE folder: it is Nano's to make.
        mkdirs(card);
        art.update(GAME, now(), ArtCheck::draw);
        check(card.list().length == 0, "nothing on a card without the ES-DE folder");
    }

    private static void deletesOnlyItsOwn() throws IOException {
        reset();
        write(in(storeMedia(), "covers", ".png"), picture());
        write(in(storeMedia(), "covers", ".jpg"), picture());
        write(in(storeMedia(), "miximages", ".png"), Art.mark(icon()));
        write(in(internal, "covers", ".png"), Art.mark(icon(), "org.gammaosnextimproved.androidgames"));
        File other = Art.file(storeMedia(), "miximages", "Dungeons", ".png");
        write(other, Art.mark(icon()));
        store().delete(GAME);
        check(in(storeMedia(), "covers", ".png").exists(), "the user's .png stays");
        check(in(storeMedia(), "covers", ".jpg").exists(), "the user's .jpg stays");
        check(!in(storeMedia(), "miximages", ".png").exists(), "the icon goes");
        check(!in(internal, "covers", ".png").exists(), "an older build's in the fixed folder too");
        check(other.exists(), "another game's icon stays");
    }

    private static void marksTheFirstTestBuildsArt() throws IOException {
        reset();
        File cover = in(internal, "covers", ".png");
        File mix = in(internal, "miximages", ".png");
        write(cover, icon());
        write(mix, picture());
        check(store().adopt(GAME, icon()), "done");
        check(Art.isOurs(cover), "the game's own icon gets the mark");
        check(Arrays.equals(read(mix), picture()), "any other picture stays the user's");
    }

    private static void sweepsTheIconsOfGamesThatAreGone() throws IOException {
        reset();
        Art art = store();
        File[] kept = {in(storeMedia(), "covers", ".png"), Art.file(storeMedia(), "covers", "Removed", ".png"),
                Art.file(storeMedia(), "miximages", "Removed", ".jpg"), Art.file(storeMedia(), "covers", "tetris", ".png"),
                Art.file(storeMedia(), "screenshots", "Removed", ".png"), new File(storeMedia(), "psx/covers/Removed.png")};
        write(kept[0], Art.mark(icon()));
        write(kept[1], picture());
        write(kept[2], picture());
        write(kept[3], Art.mark(icon()));
        write(kept[4], Art.mark(icon()));
        write(kept[5], Art.mark(icon()));
        File[] gone = {Art.file(storeMedia(), "miximages", "Removed", ".png"), Art.file(internal, "covers", "Removed", ".png"),
                Art.file(internal, "miximages", "Old Name", ".png"), temp(Art.file(storeMedia(), "covers", "Removed", ".png"))};
        for (File f : gone) write(f, Art.mark(icon()));
        File usersTemp = temp(Art.file(storeMedia(), "covers", "Other", ".png"));
        write(usersTemp, picture());
        java.util.List<String> games = Arrays.asList(GAME, "Tetris");
        // The card out: nothing is known of its games' art, and nothing is touched.
        File away = new File(work, "away");
        check(card.renameTo(away), "the card is out");
        check(art.sweep(games) == 0 && gone[1].exists(), "nothing deleted while the card is out");
        check(away.renameTo(card), "the card is in");
        check(art.sweep(games) == gone.length, "the number deleted");
        for (File f : gone) check(!f.exists(), "gone: " + f);
        for (File f : kept) check(f.exists(), "kept: " + f);
        check(Arrays.equals(read(kept[1]), picture()), "the user's cover of a removed game as it was");
        check(usersTemp.exists(), "a half-written file that is not ours stays");
        check(art.sweep(games) == 0, "nothing more to delete");
        // The chosen media folder too.
        File chosen = new File(work, "chosen");
        File old = Art.file(chosen, "covers", "Removed", ".png");
        write(old, Art.mark(icon()));
        check(new Art("", chosen.getPath(), internal).sweep(games) == 1 && !old.exists(), "one in the chosen folder");
    }

    private static void clearsWhatAnInterruptedWriteLeft() throws IOException {
        // The device went off while an icon was written: with the icon there, with a picture, and
        // for a game that is removed. Empty or cut short, so without the mark.
        for (byte[] left : new byte[][] {new byte[0], Arrays.copyOf(icon(), 20)}) {
            reset();
            File cover = in(storeMedia(), "covers", ".png");
            store().update(GAME, now(), ArtCheck::draw);
            write(temp(cover), left);
            store().update(GAME, now() - HOUR, ArtCheck::draw);
            check(only(cover) && Art.isOurs(cover), "gone beside the icon");
            write(cover, picture());
            write(temp(cover), left);
            store().update(GAME, now() - HOUR, ArtCheck::draw);
            check(only(cover) && Arrays.equals(read(cover), picture()), "gone beside a picture, which stays");
            write(temp(cover), left);
            store().delete(GAME);
            check(only(cover), "gone with the game");
        }
    }

    // ---- the folders and pictures ----

    private static void reset() throws IOException {
        remove(work);
        internal = new File(work, "emulated/ES-DE/downloaded_media");
        card = new File(work, "12AB-34CD");
        mkdirs(new File(card, "ES-DE"));
        icons = 0;
    }

    private static Art store() {
        return new Art(card + "/ES-DE", "", internal);
    }

    private static File storeMedia() {
        return new File(card, "ES-DE/downloaded_media");
    }

    private static File media(String esdeDir, String mediaDir) {
        return new Art(esdeDir, mediaDir, internal).media;
    }

    /** The temporary file of an icon being written. */
    private static File temp(File art) {
        return new File(art.getParentFile(), "." + art.getName() + ".tmp");
    }

    /** f is the only file in its folder. */
    private static boolean only(File f) {
        return Arrays.equals(f.getParentFile().list(), new String[] {f.getName()});
    }

    private static File in(File media, String folder, String type) {
        return new File(media, "androidgames/" + folder + "/" + GAME + type);
    }

    /** A PNG as far as Art looks: a signature and IHDR (33 bytes), then the rest. */
    private static byte[] png(String rest) {
        return ("\211PNG....IHDR 25 bytes long, always".substring(0, 33) + rest + " and so on until the end of the file")
                .getBytes(StandardCharsets.ISO_8859_1);
    }

    private static byte[] icon() {
        return png("the game's icon");
    }

    private static byte[] draw() {
        icons++;
        return icon();
    }

    private static byte[] picture() {
        return png("a cover");
    }

    private static long now() {
        return System.currentTimeMillis();
    }

    private static void mkdirs(File f) {
        check(f.isDirectory() || f.mkdirs(), "made " + f);
    }

    private static void write(File f, byte[] data) throws IOException {
        mkdirs(f.getParentFile());
        Files.write(f.toPath(), data);
    }

    private static byte[] read(File f) throws IOException {
        return Files.readAllBytes(f.toPath());
    }

    private static void remove(File top) throws IOException {
        if (!top.exists()) return;
        try (Stream<java.nio.file.Path> all = Files.walk(top.toPath())) {
            all.sorted(Comparator.reverseOrder()).map(java.nio.file.Path::toFile).forEach(File::delete);
        }
    }

    private static void check(boolean ok, String what) {
        if (ok) return;
        System.out.println("FAIL: " + what + " (" + Thread.currentThread().getStackTrace()[2] + ")");
        System.exit(1);
    }
}
