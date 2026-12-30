// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use super::*;
use crate::testing::Folder;

const CAPABILITIES: &str = "<themeCapabilities><themeName> Mini </themeName>\
    <variant name='grid'><label language='de_DE'>Raster</label><label>Grid</label>\
        <override><trigger>noMedia</trigger><mediaType>cover, video</mediaType><useVariant>list</useVariant></override>\
    </variant>\
    <variant name='list'><selectable>No</selectable></variant><variant/>\
    <colorScheme name='dark'/><colorScheme name='light'/>\
    <aspectRatio>4:3</aspectRatio><aspectRatio>21:9</aspectRatio>\
    <fontSize>small</fontSize><fontSize>medium</fontSize><language>en_US</language><language>de_DE</language>\
    <transitions name='quick'><systemToGamelist>slide</systemToGamelist></transitions>\
    <transitions name='calm'><gamelistToSystem>fade</gamelistToSystem></transitions></themeCapabilities>";

/// A theme set of one theme.xml, and what is chosen in it.
struct Set {
    folder: Folder,
    request: Request,
    log: Vec<String>,
}

impl Set {
    fn new(theme: &str) -> Self {
        let folder = Folder::new();
        folder.make("set/sub");
        folder.write("set/capabilities.xml", CAPABILITIES.as_bytes());
        folder.write(
            "set/theme.xml",
            format!("<theme>{theme}</theme>").as_bytes(),
        );
        let request = Request {
            folder: folder.at("set"),
            screen: 1.3333,
            locale: b"en_US".into(),
            variables: vec![(b"system.theme".into(), b"snes".into())],
            ..Request::default()
        };
        Self {
            folder,
            request,
            log: Vec::new(),
        }
    }

    fn file(self, name: &str, theme: &str) -> Self {
        let text = format!("<theme>{theme}</theme>");
        self.folder.write(&format!("set/{name}"), text.as_bytes());
        self
    }

    fn load(&mut self) -> Loaded {
        let mut log = |line: &[u8]| self.log.push(line.escape_ascii().to_string());
        load(&self.request, &AtomicBool::new(false), &mut log)
    }

    /// A property of the system view, and of the theme that loads.
    fn property(&mut self, kind: &'static str, name: &str, property: &str) -> Option<Value> {
        let loaded = self.load();
        assert_eq!(loaded.error, "");
        let elements = &loaded.views.get("system")?.elements;
        elements
            .get(&(kind, name.into()))?
            .get(property.as_bytes())
            .cloned()
    }

    fn text(&mut self) -> String {
        match self.property("text", "t", "text") {
            Some(Value::Text(text)) => String::from_utf8(text).unwrap(),
            other => format!("{other:?}"),
        }
    }
}

const TEXT: &str = "<view name='system'><text name='t'><text>${v}</text></text></view>";

fn v(value: &str) -> String {
    format!("<variables><v>{value}</v></variables>")
}

#[test]
fn blocks_count_when_they_are_chosen_and_in_their_order() {
    // A view takes the value there is when it is read: the variants and aspect ratios come after it.
    let late = format!("<variant name='grid'>{}</variant>", v("late"));
    assert_eq!(
        Set::new(&[&v("first"), TEXT, &late].concat()).text(),
        "first"
    );
    for (block, name, chosen) in [
        ("colorScheme", "light, dark", true),
        ("colorScheme", "light", false),
        ("colorScheme", "all", false),
        ("fontSize", "medium", true),
        ("fontSize", "all", true),
        ("fontSize", "small", false),
        ("language", "en_US", true),
        ("language", "de_DE", false),
        ("variant", "all", true),
        ("variant", "grid list", true),
        ("variant", "list", false),
        ("aspectRatio", "4:3", true),
        ("aspectRatio", "21:9", false),
    ] {
        // Whatever comes first in the file, the file's own variables are read before its blocks.
        let theme = format!(
            "<{block} name='{name}'>{}{TEXT}</{block}>{}{TEXT}",
            v("block"),
            v("own")
        );
        let expected = if chosen { "block" } else { "own" };
        assert_eq!(Set::new(&theme).text(), expected, "{block} {name}");
    }
    let any = format!("<language>{}</language>{TEXT}", v("any"));
    assert_eq!(Set::new(&any).text(), "any");
}

#[test]
fn a_choice_that_the_theme_does_not_have_is_replaced() {
    let sizes = |all: &[&str]| {
        all.iter()
            .map(|one| one.as_bytes().to_vec())
            .collect::<Vec<_>>()
    };
    assert_eq!(font_size(b"", &sizes(&["small", "medium"])), b"medium");
    assert_eq!(font_size(b"x", &sizes(&["small", "large"])), b"small");
    assert_eq!(font_size(b"large", &sizes(&["small", "large"])), b"large");
    assert_eq!(font_size(b"x", &[]), b"medium");

    let ratios = sizes(&["16:10", "4:3", "own"]);
    assert_eq!(aspect_ratio(b"own", &ratios, 1.0), b"own");
    assert_eq!(aspect_ratio(b"automatic", &ratios, 1.3), b"4:3");
    assert_eq!(aspect_ratio(b"21:9", &ratios, 1.6), b"16:10");
    assert_eq!(
        aspect_ratio(b"", &ratios, 1.78),
        b"16:9",
        "nearer than 16:10, and not in the theme"
    );
    assert_eq!(aspect_ratio(b"", &[], 1.3), b"");
    assert_eq!(aspect_ratio(b"", &ratios, f32::NAN), b"16:9");

    let languages = sizes(&["en_US", "pt_BR", "e"]);
    assert_eq!(language(b"pt_PT", &languages), b"pt_BR");
    assert_eq!(language(b"ja_JP", &languages), b"en_US");
    assert_eq!(language(b"ja_JP", &[]), b"");
}

#[test]
fn variables_go_in_until_none_is_left() {
    let variables: Variables = [
        ("a", "${b}!"),
        ("b", "x"),
        ("me", "${me}"),
        ("system.name", "s"),
    ]
    .map(|(name, value)| (name.into(), value.into()))
    .into();
    let never = AtomicBool::new(false);
    let put = |text: &str, system| {
        let value = put_in(
            text.as_bytes(),
            &variables,
            system,
            &mut Budget::new(&never),
        )
        .unwrap();
        String::from_utf8(value.into_owned()).unwrap()
    };
    for (text, value) in [
        ("${a}${b}", "x!x"),
        ("${none}y", "y"),
        ("${b", "${b"),
        ("${me}", "${me}"),
        ("$${b}}", "$x}"),
        ("${system.name}${system.name.noCollections}", "ss"),
        ("${system.name.autoCollections}", "\x08"),
    ] {
        assert_eq!(put(text, System::Resolved), value, "{text}");
    }
    let kept = put(
        "${a}${system.name.noCollections}${system.x.customCollections}",
        System::Kept,
    );
    assert_eq!(kept, "x!${system.name}\x08");
}

#[test]
fn a_theme_that_needs_too_much_is_refused() {
    let double: String = (0..40)
        .map(|i| format!("<a{}>${{a{i}}}${{a{i}}}</a{}>", i + 1, i + 1))
        .collect();
    let mut set = Set::new(&format!("<variables><a0>xxxx</a0>{double}</variables>"));
    let loaded = set.load();
    assert_eq!(
        loaded.error,
        "theme too large: a substituted value over 64 KB"
    );
    assert!(loaded.views.is_empty() && loaded.capabilities.is_some());
    assert!(set.log[0].ends_with("refused: a substituted value over 64 KB"));

    let twice = "<include>./a.xml</include><include>./b.xml</include>";
    let mut set = Set::new(twice).file("a.xml", twice).file("b.xml", twice);
    assert_eq!(set.load().error, "", "a file inside itself is left out");
    assert!(
        set.log
            .iter()
            .any(|line| line.starts_with("include cycle ignored: "))
    );

    let names = (0..500)
        .map(|i| i.to_string())
        .collect::<Vec<_>>()
        .join(",");
    let image = format!("<image name='{names}'><pos>1 1</pos></image>");
    let view = format!("<view name='all'>{}</view>", image.repeat(110));
    assert_eq!(
        Set::new(&view).load().error,
        "theme too large: more than 200000 values"
    );
}

#[test]
fn a_load_can_be_cancelled() {
    let set = Set::new(TEXT);
    let loaded = load(&set.request, &AtomicBool::new(true), &mut |_| {});
    assert_eq!(loaded.error, "cancelled");
}

#[test]
fn a_view_has_no_more_elements_than_can_be_drawn() {
    let names = |from: usize| {
        (from..from + 1500)
            .map(|i| i.to_string())
            .collect::<Vec<_>>()
            .join(" ")
    };
    let view = format!(
        "<view name='all'><image name='{}'/><text name='{}'/></view>",
        names(0),
        names(0)
    );
    let loaded = Set::new(&view).load();
    assert_eq!(loaded.views["gamelist"].elements.len(), MAX_ELEMENTS);
}

#[test]
fn files_and_paths_stay_in_the_theme_s_folder() {
    let theme = "<include>../out.xml</include><include>./link.xml</include><include>./sub</include>\
        <include> ./sub/in.xml </include>\
        <view name='system'><image name='i'><path>${v}</path><default>../out.png</default></image>\
        <text name='t'><text>${v}</text></text></view>";
    let mut set = Set::new(theme).file("sub/in.xml", &v("./../a.png"));
    set.folder
        .write("out.xml", format!("<theme>{}</theme>", v("out")).as_bytes());
    std::os::unix::fs::symlink("../out.xml", set.folder.path("set/link.xml")).unwrap();
    let path = set.folder.at("set/a.png");
    assert_eq!(
        set.property("image", "i", "path"),
        Some(Value::Path(path)),
        "from the file that has it"
    );
    assert_eq!(set.property("image", "i", "default"), None);
    set.log.clear();
    set.load();
    let kinds: Vec<_> = set
        .log
        .iter()
        .map(|line| line.split(": ").next().unwrap())
        .collect();
    let outside = "include outside the theme folder ignored";
    assert_eq!(
        kinds,
        [outside, outside, "path outside the theme folder ignored"]
    );
}

#[test]
fn a_view_draws_by_depth_and_has_one_primary() {
    let theme = "<view name='system'><text name='b'/><image name='z'/><image name='a'><zIndex>40</zIndex></image>\
        <carousel name='games'><itemScale>2</itemScale></carousel>\
        <carousel name='all'><itemScale>1</itemScale></carousel>\
        <grid name='g'/><textlist name='t'/></view>";
    let loaded = Set::new(theme).load();
    let view = &loaded.views["system"];
    let names: Vec<_> = view
        .elements
        .keys()
        .map(|(kind, name)| (*kind, name.as_slice()))
        .collect();
    let expected: [(&str, &[u8]); 4] = [
        ("carousel", b"all"),
        ("image", b"a"),
        ("image", b"z"),
        ("text", b"b"),
    ];
    assert_eq!(names, expected);
    let scale = &view.elements[&("carousel", b"all".to_vec())][b"itemScale".as_slice()];
    assert_eq!(*scale, Value::Float(2.0), "the later one's");
    assert_eq!(view.draw_order(), [2, 1, 3, 0]);
}

#[test]
fn a_property_is_read_as_its_kind() {
    for (kind, text, value) in [
        (Kind::Pair, "0.5 -1e9 3", Value::Pair([0.5, -10000.0])),
        (Kind::Pair, "nan,1", Value::Pair([0.0, 0.0])),
        (Kind::Pair, "1", Value::Pair([1.0, 0.0])),
        (Kind::Color, "#0102FF", Value::Color(0x0102_ffff)),
        (Kind::Color, "01020304", Value::Color(0x0102_0304)),
        (Kind::Color, "red", Value::Color(u32::MAX)),
        (Kind::Float, "1e999", Value::Float(0.0)),
        (Kind::Float, "x", Value::Float(0.0)),
        (Kind::Unsigned, "4294967297", Value::Unsigned(1)),
        (Kind::Unsigned, "-1", Value::Unsigned(u32::MAX)),
        (Kind::Bool, "yes", Value::Bool(true)),
        (Kind::Bool, "on", Value::Bool(false)),
    ] {
        assert_eq!(Value::read(kind, text.as_bytes()), value, "{text}");
    }
    let icon = "<view name='system'><badges name='b'><customBadgeIcon badge='folder'>./f.svg</customBadgeIcon>\
        <customBadgeIcon>./g.svg</customBadgeIcon></badges></view>";
    let mut set = Set::new(icon);
    let path = set.folder.at("set/f.svg");
    assert_eq!(
        set.property("badges", "b", "customBadgeIcon:folder"),
        Some(Value::Path(path))
    );
}

#[test]
fn capabilities_say_what_there_is_to_choose() {
    let set = Set::new("");
    let all = read_capabilities(&set.request.folder).unwrap();
    assert_eq!(all.theme_name, b"Mini");
    assert_eq!(
        (all.variants.len(), all.transitions.len()),
        (2, 2),
        "one without a name is left out"
    );
    assert_eq!(all.variants[0].label, b"Grid");
    assert_eq!(all.variants[0].no_media_types, [b"cover", b"video"]);
    assert!(all.variants[0].selectable && !all.variants[1].selectable);

    let choose = |selected: &str, has: &str| {
        let variant = variant_for_media(selected.as_bytes(), &all.variants, |types| {
            types.contains(&has.into())
        });
        String::from_utf8(variant).unwrap()
    };
    assert_eq!(choose("", "fanart"), "list");
    assert_eq!(choose("grid", "video"), "grid");
    assert_eq!(choose("", "video"), "");
    assert_eq!(choose("list", "none"), "list");
    assert!(read_capabilities(&set.folder.at("")).is_none());
}

#[test]
fn a_variant_names_its_transitions() {
    let calm = "<variant name='list'><transitions> calm </transitions></variant>";
    let mut set = Set::new(calm);
    let loaded = set.load();
    assert_eq!(
        (loaded.to_gamelist, loaded.to_system),
        (Animation::Slide, Animation::Instant)
    );
    set.request.variant = b"list".into();
    let loaded = set.load();
    assert_eq!(
        (loaded.to_gamelist, loaded.to_system),
        (Animation::Instant, Animation::Fade)
    );
}

#[test]
fn a_system_can_have_a_theme_of_its_own() {
    let mut set = Set::new("").file("sub/theme.xml", &[&v("sub"), TEXT].concat());
    set.request.system = b"sub".into();
    assert_eq!(set.text(), "sub");
    std::fs::remove_file(set.folder.path("set/sub/theme.xml")).unwrap();
    std::fs::remove_file(set.folder.path("set/theme.xml")).unwrap();
    assert_eq!(set.load().error, "missing theme.xml");
    set.folder.write("set/theme.xml", b"<theme>");
    assert_eq!(set.load().error, "theme.xml parse error");
    set.folder.write("set/capabilities.xml", b"");
    assert_eq!(set.load().error, "missing or invalid capabilities.xml");
}
