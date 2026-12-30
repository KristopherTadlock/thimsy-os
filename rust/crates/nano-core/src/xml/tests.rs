// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use super::*;

/// The document as a tag for each element: its name, `[text]` and what is in it. "error" for none.
fn read(text: impl AsRef<[u8]>) -> String {
    fn show(element: Element) -> String {
        let text = |text: Cow<[u8]>| format!("[{}]", text.escape_ascii());
        let children: String = element.children().map(show).collect();
        let name = element.name().escape_ascii();
        format!(
            "<{name}{}{children}>",
            element.text().map_or_else(String::new, text)
        )
    }
    Document::parse(text.as_ref()).map_or_else(
        || "error".into(),
        |document| document.top().children().map(show).collect(),
    )
}

fn attribute(tag: &str, name: &str) -> Option<String> {
    let document = Document::parse(tag.as_bytes())?;
    let value = document.top().children().next()?.attribute(name)?;
    Some(value.escape_ascii().to_string())
}

#[test]
fn a_document_is_its_elements_in_their_order() {
    let text = "\u{feff}<?xml version=\"1.0\"?>\n<!-- c --><!DOCTYPE a>\n\
        <a>\n  <b>one</b>\n  <c/><b x='1'> two </b></a>\n";
    assert_eq!(read(text), "<a<b[one]><c><b[ two ]>>");
    let document = Document::parse(text.as_bytes()).unwrap();
    let a = document.top().child("a").unwrap();
    assert_eq!(a.children_named("b").count(), 2);
    assert!(a.child("d").is_none() && document.top().child("b").is_none());
}

#[test]
fn an_element_s_text_is_what_it_begins_with() {
    assert_eq!(read("<a>one<b/>two</a>"), "<a[one]<b>>");
    assert_eq!(read("<a><b/>two</a>"), "<a<b>>");
    assert_eq!(read("<a><!-- c -->one<!-- c -->two</a>"), "<a[one]>");
    assert_eq!(read("<a><!x>one</a>"), "<a>");
    assert_eq!(read("<a> \n </a><b></b>"), "<a><b>");
    assert_eq!(
        read("<a><![CDATA[ <b> &amp;\r\n]]>two</a>"),
        "<a[ <b> &amp;\\n]>"
    );
    assert_eq!(read("<a><![CDATA[]]></a>"), "<a[]>");
}

#[test]
fn references_and_line_ends_are_decoded() {
    assert_eq!(read("<a>&lt;&gt;&amp;&quot;&apos;</a>"), "<a[<>&\\\"\\']>");
    assert_eq!(
        read("<a>&#65;&#x42;&#xE9;&#x20ac;&#x1f600;&#xd800;</a>"),
        "<a[AB\\xc3\\xa9\\xe2\\x82\\xac\\xf0\\x9f\\x98\\x80\\xed\\xa0\\x80]>"
    );
    // Those that are none stay as they are written.
    for text in [
        "&",
        "& ",
        "&amp",
        "&AMP;",
        "&x;",
        "&#",
        "&#x",
        "&#12a;",
        "&#xg;",
        "&#x110000;",
        "&#99999999999;",
    ] {
        assert_eq!(
            read(format!("<a>x&amp;{text}</a>")),
            format!("<a[x&{text}]>")
        );
    }
    assert_eq!(
        read("<a>1\r2\n3\r\n4\n\r5\r\r6</a>"),
        "<a[1\\n2\\n3\\n4\\n5\\n\\n6]>"
    );
    // A text has no NUL.
    assert_eq!(read("<a>x&#0;y</a><b>&#;</b>"), "<a[x]><b[]>");
}

#[test]
fn attributes_are_found_by_their_names() {
    assert_eq!(
        attribute("<a b='1' c = \"2\"d='3>&lt;\r\n'/>", "d").unwrap(),
        "3><\\n"
    );
    assert_eq!(attribute("<a b='1' c=\"it's\"/>", "c").unwrap(), "it\\'s");
    assert_eq!(attribute("<a b='1'/>", "c"), None);
    for tag in [
        "<a b/>",
        "<a b=1/>",
        "<a b='1/>",
        "<a ='1'/>",
        "<a b='1' b='2'/>",
        "<a 1='1'/>",
        "<a / >",
    ] {
        assert_eq!(read(tag), "error", "{tag}");
    }
    let many: String = (0..FEW + 5).map(|i| format!(" a{i}=''")).collect();
    assert_eq!(read(format!("<a{many}/>")), "<a>");
    for twice in [0, FEW - 1, FEW, FEW + 4] {
        assert_eq!(read(format!("<a{many} a{twice}=''/>")), "error", "{twice}");
    }
}

#[test]
fn what_is_not_whole_is_no_document() {
    for text in [
        "",
        " \n",
        "\u{feff}",
        "<",
        "<a",
        "<a>",
        "<a><b></a>",
        "<a></b>",
        "<a></A>",
        "<a>one",
        "<a/>one",
        "<1/>",
        "<-a/>",
        "<a></ a>",
        "<!--",
        "<!-- --",
        "<a><![CDATA[ ]]</a>",
        "<?xml",
        "<!x",
        "<a/><?xml?>",
        "<!-- c --><?xml?>",
        "<a><?xml?></a>",
        "<>",
        "</>",
        "\0<a/>",
        "<a>\0</a>",
    ] {
        assert_eq!(read(text), "error", "{text:?}");
    }
}

#[test]
fn what_xml_would_refuse_and_tinyxml2_takes() {
    for (text, document) in [
        ("one<a/><b/>", "<a><b>"),
        ("< a>one</a b='1' >", "<a[one]>"),
        ("<a/></a> <<<", "<a>"),
        ("</a><b/>", ""),
        ("<a></a/></a>", "<a<a>>"),
        ("<a b='<'/>", "<a>"),
        ("<?x?><?y?><a/>", "<a>"),
        ("<a:b.c-1/>", "<a:b.c-1>"),
        ("<a/>\0<", "<a>"),
        ("\u{feff} ", ""),
    ] {
        assert_eq!(read(text), document, "{text:?}");
    }
    assert_eq!(read(b"<\xff>\x80</\xff>"), "<\\xff[\\x80]>");
}

#[test]
fn elements_inside_each_other_have_a_limit() {
    let nested = |depth| "<a>".repeat(depth) + &"</a>".repeat(depth);
    assert!(Document::parse(nested(MAX_DEPTH).as_bytes()).is_some());
    assert!(Document::parse(nested(MAX_DEPTH + 1).as_bytes()).is_none());
    assert!(Document::parse("<a>".repeat(1_000_000).as_bytes()).is_none());
}

/// Each of these took a time that grew with the square of its size.
#[test]
fn a_hostile_file_takes_no_time() {
    let many = 300_000;
    for text in [
        format!("<a>{}</a>", "&#x".repeat(many)),
        format!("<a>{}</a>", "&#1".repeat(many)),
        format!("<a>{}</a>", "&".repeat(many)),
        format!(
            "<a {}/>",
            (0..many)
                .map(|i| format!("a{i}=''"))
                .collect::<Vec<_>>()
                .join(" ")
        ),
        "<a/>".repeat(many),
        format!("<!--{}-->", "--".repeat(many)),
    ] {
        let document = Document::parse(text.as_bytes()).unwrap();
        assert!(
            document
                .top()
                .children()
                .all(|one| one.text().is_none_or(|text| text.len() >= many))
        );
    }
}
