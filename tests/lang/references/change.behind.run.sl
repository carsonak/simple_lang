//@ rule: ref.change
//@ rule: ref.coroutine
import std.collections;
struct Page { title: String; lines: collections.Vec![i64]; }
struct Book {
    pages: collections.Vec![Page];
    count: i64;
    first: Page;
    names: collections.Vec![str];

    fun use_before(self: *mut Self) {
        const first = self.pages[0].&;
        println(first.title);
        self.pages.push(new_page("second"));
        println(self.pages[1].title);
    }
    // Fields beside each other do not matter to each other.
    fun other_fields(self: *mut Self) {
        const first = self.pages[0].&;
        self.count += 1;
        self.first.title.push_str("!");
        self.first.lines.push(2);
        println(f"{first.title} {self.count}");
        for page <- self.pages { self.count += page.lines.len() as i64; }
        println(self.count);
        both(self.first.title.&mut, self.first.lines.&mut);
        println(f"{self.first.title} {self.first.lines.len()}");
    }
    fun other_tasks(self: *mut Self) {
        const a = cor add(self.count.&mut);
        const b = cor size(self.first.&);
        println(self.pages.len());
        println(wait b);
        wait a;
        println(self.count);
    }
    // The texts are not in the list, so they stay when it changes.
    fun what_it_refers_to(self: *mut Self) {
        const name = self.names[0];
        self.names.push("other");
        self.names.clear();
        println(name);
    }
    // A pointer stays usable after a change through one made from it.
    fun handed_on(self: *mut Self) {
        const page = self.first.&mut;
        const title = page.title.&mut;
        title.push_str("?");
        page.lines.push(3);
        println(f"{self.first.title} {self.first.lines.len()}");
    }
}
fun new_page(title: str) -> Page {
    return Page.{ title: String(title), lines: collections.Vec.from([1]) };
}
fun both(title: *mut String, lines: *mut collections.Vec![i64]) { title.push_str("+"); lines.push(1); }
fun add(n: *mut i64) { n.* += 1; }
fun size(page: *Page) -> usize { return page.lines.len(); }
fun main() {
    var pages = collections.Vec![Page]();
    pages.push(new_page("one"));
    var book = Book.{ pages: move pages, count: 0, first: new_page("first"),
                      names: collections.Vec.from(["name"]) };
    book.use_before();
    book.other_fields();
    book.other_tasks();
    book.what_it_refers_to();
    book.handed_on();
}
