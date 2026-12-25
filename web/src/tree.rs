//! A `.carve` as the app holds it: a tree of elements with text properties,
//! read the way JUCE reads them (`juce::parseXML`, then `juce::var`'s
//! conversions), so a hand-edited file means the same here as there. Nothing
//! the web version does not know is dropped: the tree is the document.

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Tree {
    pub name: String,
    props: Vec<(String, String)>,
    pub children: Vec<Tree>,
}

impl Tree {
    pub fn new(name: &str) -> Tree {
        Tree { name: name.into(), ..Tree::default() }
    }

    pub fn get(&self, key: &str) -> Option<&str> {
        self.props.iter().find(|p| p.0 == key).map(|p| p.1.as_str())
    }

    /// The property as text; empty when there is none.
    pub fn text(&self, key: &str) -> &str {
        self.get(key).unwrap_or_default()
    }

    pub fn number(&self, key: &str, default: f64) -> f64 {
        self.get(key).map_or(default, read_double)
    }

    /// As a float property is read, for a value that goes on as a double.
    pub fn float(&self, key: &str, default: f64) -> f64 {
        f64::from(self.number(key, default) as f32)
    }

    pub fn int(&self, key: &str, default: i32) -> i32 {
        self.get(key).map_or(default, read_int)
    }

    pub fn flag(&self, key: &str, default: bool) -> bool {
        self.get(key).map_or(default, read_bool)
    }

    pub fn set(&mut self, key: &str, value: impl ToString) {
        let value = value.to_string();
        match self.props.iter_mut().find(|p| p.0 == key) {
            Some(p) => p.1 = value,
            None => self.props.push((key.into(), value)),
        }
    }

    pub fn remove(&mut self, key: &str) {
        self.props.retain(|p| p.0 != key);
    }

    pub fn props(&self) -> impl Iterator<Item = (&str, &str)> {
        self.props.iter().map(|p| (p.0.as_str(), p.1.as_str()))
    }

    /// The first child of that name (`getChildWithName`).
    pub fn child(&self, name: &str) -> Option<&Tree> {
        self.children.iter().find(|c| c.name == name)
    }

    pub fn child_mut(&mut self, name: &str) -> Option<&mut Tree> {
        self.children.iter_mut().find(|c| c.name == name)
    }

    pub fn all<'a>(&'a self, name: &'a str) -> impl Iterator<Item = &'a Tree> {
        self.children.iter().filter(move |c| c.name == name)
    }

    /// The `item`s in the `list` child: GENERATORS' GENERATORs.
    pub fn list<'a>(&'a self, list: &str, item: &'a str) -> impl Iterator<Item = &'a Tree> {
        self.child(list).into_iter().flat_map(move |l| l.all(item))
    }
}

impl Tree {
    /// As the app's files are laid out (juce::ValueTree::toXmlString), but
    /// for where long lines break.
    pub fn to_xml(&self) -> String {
        let mut out = String::from("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n\n");
        self.write_xml(&mut out, 0);
        out
    }

    fn write_xml(&self, out: &mut String, depth: usize) {
        let indent = "  ".repeat(depth);
        out.push_str(&format!("{indent}<{}", self.name));
        for (key, value) in &self.props {
            out.push_str(&format!(" {key}=\""));
            for c in value.chars() {
                match c {
                    '&' => out.push_str("&amp;"),
                    '<' => out.push_str("&lt;"),
                    '>' => out.push_str("&gt;"),
                    '"' => out.push_str("&quot;"),
                    // A parser would make spaces of these.
                    c if c < ' ' => out.push_str(&format!("&#{};", c as u32)),
                    c => out.push(c),
                }
            }
            out.push('"');
        }
        if self.children.is_empty() {
            out.push_str("/>\n");
            return;
        }
        out.push_str(">\n");
        for child in &self.children {
            child.write_xml(out, depth + 1);
        }
        out.push_str(&format!("{indent}</{}>\n", self.name));
    }
}

/// The number a text starts with, and how many bytes it takes
/// (juce::CharacterFunctions::readDoubleValue): 0 for none.
pub fn read_double(text: &str) -> f64 {
    let t = text.trim_start();
    let (sign, body) = match t.as_bytes().first() {
        Some(b'-') => (-1.0, &t[1..]),
        Some(b'+') => (1.0, &t[1..]),
        _ => (1.0, t),
    };
    let head = body.get(..3).unwrap_or_default().to_ascii_lowercase();
    if head == "nan" {
        return f64::NAN;
    }
    if head == "inf" {
        return sign * f64::INFINITY;
    }
    let b = body.as_bytes();
    let digits = |mut i: usize| {
        while b.get(i).is_some_and(u8::is_ascii_digit) {
            i += 1;
        }
        i
    };
    let mut end = digits(0);
    if b.get(end) == Some(&b'.') {
        end = digits(end + 1);
    }
    if matches!(b.get(end), Some(b'e' | b'E')) {
        let from = end + 1 + usize::from(matches!(b.get(end + 1), Some(b'-' | b'+')));
        let to = digits(from);
        if to > from {
            end = to;
        }
    }
    sign * body[..end].parse::<f64>().unwrap_or(0.0)
}

pub fn read_int(text: &str) -> i32 {
    let t = text.trim_start();
    let (negative, body) = match t.strip_prefix('-') {
        Some(rest) => (true, rest),
        None => (false, t.strip_prefix('+').unwrap_or(t)),
    };
    let mut n = 0i32;
    for d in body.bytes().take_while(u8::is_ascii_digit) {
        n = n.wrapping_mul(10).wrapping_add(i32::from(d - b'0'));
    }
    if negative { n.wrapping_neg() } else { n }
}

fn read_bool(text: &str) -> bool {
    let t = text.trim();
    read_int(text) != 0 || t.eq_ignore_ascii_case("true") || t.eq_ignore_ascii_case("yes")
}

// ---------------------------------------------------------------------------
// XML: elements and attributes. A `.carve` has no text between them, and what
// there is is skipped.

/// How deep elements may sit in each other: far past any song, short of the
/// stack a page's wasm has.
const MAX_DEPTH: usize = 64;

pub fn parse(xml: &str) -> Result<Tree, String> {
    let mut p = Parser { s: xml, at: 0 };
    p.skip_to_element()?;
    p.element(0)
}

struct Parser<'a> {
    s: &'a str,
    at: usize,
}

impl Parser<'_> {
    fn rest(&self) -> &str {
        &self.s[self.at..]
    }

    fn fail<T>(&self, what: &str) -> Result<T, String> {
        let line = self.s[..self.at].matches('\n').count() + 1;
        Err(format!("line {line}: {what}"))
    }

    fn space(&mut self) {
        let r = self.rest();
        self.at += r.len() - r.trim_start().len();
    }

    fn skip_past(&mut self, end: &str) -> Result<(), String> {
        match self.rest().find(end) {
            Some(i) => {
                self.at += i + end.len();
                Ok(())
            }
            None => self.fail(&format!("no {end}")),
        }
    }

    /// Past text, comments, declarations and the like, to an element's `<`
    /// or a closing tag's.
    fn skip_to_element(&mut self) -> Result<(), String> {
        loop {
            match self.rest().find('<') {
                Some(i) => self.at += i,
                None => return self.fail("the file ends too soon"),
            }
            let r = self.rest();
            if r.starts_with("<!--") {
                self.skip_past("-->")?;
            } else if r.starts_with("<![CDATA[") {
                self.skip_past("]]>")?;
            } else if r.starts_with("<?") {
                self.skip_past("?>")?;
            } else if r.starts_with("<!") {
                self.skip_past(">")?;
            } else {
                return Ok(());
            }
        }
    }

    fn name(&mut self) -> Result<String, String> {
        let r = self.rest();
        let end = r.find(|c: char| !(c.is_alphanumeric() || "_-:.".contains(c))).unwrap_or(r.len());
        if end == 0 {
            return self.fail("a name is missing");
        }
        let name = r[..end].to_string();
        self.at += end;
        Ok(name)
    }

    fn element(&mut self, depth: usize) -> Result<Tree, String> {
        if depth > MAX_DEPTH {
            return self.fail("elements nested too deep");
        }
        self.at += 1; // <
        let mut tree = Tree::new(&self.name()?);
        loop {
            self.space();
            if self.rest().starts_with("/>") {
                self.at += 2;
                return Ok(tree);
            }
            if self.rest().starts_with('>') {
                self.at += 1;
                break;
            }
            let key = self.name()?;
            self.space();
            if !self.rest().starts_with('=') {
                return self.fail(&format!("no value for {key}"));
            }
            self.at += 1;
            self.space();
            let quote = match self.rest().chars().next() {
                Some(q @ ('"' | '\'')) => q,
                _ => return self.fail(&format!("no quote before {key}'s value")),
            };
            self.at += 1;
            let Some(end) = self.rest().find(quote) else { return self.fail("a quote is not closed") };
            let value = unescape(&self.rest()[..end]);
            self.at += end + 1;
            // An attribute given twice is the first (Song::fromXml).
            if tree.get(&key).is_none() {
                tree.props.push((key, value));
            }
        }
        loop {
            self.skip_to_element()?;
            if self.rest().starts_with("</") {
                self.at += 2;
                let name = self.name()?;
                if name != tree.name {
                    return self.fail(&format!("{} closed as {name}", tree.name));
                }
                self.skip_past(">")?;
                return Ok(tree);
            }
            tree.children.push(self.element(depth + 1)?);
        }
    }
}

fn unescape(raw: &str) -> String {
    let mut out = String::with_capacity(raw.len());
    let mut rest = raw;
    while let Some(i) = rest.find('&') {
        out.push_str(&rest[..i]);
        rest = &rest[i..];
        let known = rest.find(';').and_then(|end| {
            let c = match &rest[1..end] {
                "amp" => '&',
                "lt" => '<',
                "gt" => '>',
                "quot" => '"',
                "apos" => '\'',
                e => {
                    let code = e.strip_prefix('#')?;
                    let n = match code.strip_prefix(['x', 'X']) {
                        Some(hex) => u32::from_str_radix(hex, 16).ok()?,
                        None => code.parse().ok()?,
                    };
                    char::from_u32(n)?
                }
            };
            Some((c, end + 1))
        });
        match known {
            Some((c, len)) => {
                out.push(c);
                rest = &rest[len..];
            }
            // Not one of XML's: as it stands.
            None => {
                out.push('&');
                rest = &rest[1..];
            }
        }
    }
    out.push_str(rest);
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn elements_attributes_and_entities_are_read() {
        let t = parse("<?xml version=\"1.0\"?>\n<!-- a song --><SONG name=\"A &amp; B &#x3042;&#12356;\" tempo='120.5' tempo=\"90\">\n <X/>text<Y a=\"1\"><Z/></Y></SONG>").unwrap();
        assert_eq!(t.text("name"), "A & B あい");
        assert_eq!(t.number("tempo", 0.0), 120.5);
        assert_eq!(t.children.len(), 2);
        assert_eq!(t.child("Y").unwrap().children[0].name, "Z");
    }

    #[test]
    fn a_broken_file_is_refused_with_its_line() {
        for (xml, says) in [("", "ends too soon"), ("<A>\n<B></C></A>", "line 2: B closed as C"), ("<A x=1/>", "no quote"), ("<A><B/>", "ends too soon")] {
            assert!(parse(xml).unwrap_err().contains(says), "{xml}: {:?}", parse(xml));
        }
        assert!(parse(&"<A>".repeat(100_000)).unwrap_err().contains("too deep"));
    }

    #[test]
    fn values_read_as_juce_reads_them() {
        let t = parse(r#"<A n="12.5abc" i="35.9" neg="-7" t="true" z="0" e="1e-3" bad="x" nan="nan"/>"#).unwrap();
        assert_eq!(t.number("n", 0.0), 12.5);
        assert_eq!(t.int("i", 0), 35);
        assert_eq!(t.int("neg", 0), -7);
        assert!(t.flag("t", false) && !t.flag("z", true) && t.flag("missing", true));
        assert_eq!(t.number("e", 0.0), 0.001);
        assert_eq!(t.number("bad", 5.0), 0.0);
        assert!(t.number("nan", 0.0).is_nan());
    }
}
