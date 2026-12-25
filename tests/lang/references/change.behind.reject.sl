//@ rule: ref.change
//@ rule: ref.coroutine
// What `self` leads to is checked like a variable: field by field.
import std.collections;
struct Page { title: String; lines: collections.Vec![i64]; }
struct Book {
    pages: collections.Vec![Page];
    count: i64;
    first: Page;

    fun element(self: *mut Self) {
        const first = self.pages[0].&;
        self.pages.push(new_page());
        println(first.title); //~ S0042
    }
    fun element_of_element(self: *mut Self) {
        const line = self.pages[0].lines[0].&;
        self.pages[1].lines.push(1);
        println(line.*); //~ S0042
    }
    fun by_method(self: *mut Self) {
        const line = self.pages.get(0);
        self.pages.clear();
        println(line.is_some()); //~ S0042
    }
    fun in_a_loop(self: *mut Self) {
        for page <- self.pages { //~ S0042
            println(page.title);
            self.pages.push(new_page());
        }
    }
    fun by_the_whole(self: *mut Self) {
        const title = self.first.title[..];
        self.change();
        println(title); //~ S0042
    }
    fun part_of_changed(self: *mut Self) {
        const title = self.first.title[..];
        self.first = new_page();
        println(title); //~ S0042
    }
    fun two_ways(self: *mut Self) {
        both(self.first.&mut, self.first.&mut); //~ S0042
    }
    fun two_tasks(self: *mut Self) {
        const a = cor add(self.count.&mut);
        const b = cor add(self.count.&mut); //~ S0043
        wait a;
        wait b;
    }
    fun task_and_read(self: *mut Self) {
        const a = cor add(self.count.&mut);
        println(self.count); //~ S0043
        wait a;
    }
    fun task_and_method(self: *mut Self) {
        const a = cor add(self.count.&mut);
        println(self.size()); //~ S0043
        wait a;
    }
    fun change(self: *mut Self) { self.first.title.push_str("!"); }
    fun size(self: *Self) -> i64 { return self.count; }
}
fun by_pointer(book: *mut Book) {
    const first = book.pages.&mut;
    const line = first.*[0].title[..];
    first.clear();
    println(line); //~ S0042
}
fun elements(all: []mut Page) {
    both(all[0].&mut, all[0].&mut); //~ S0042
}
fun new_page() -> Page { return Page.{ title: String("new"), lines: collections.Vec.from([1]) }; }
fun both(a: *mut Page, b: *mut Page) { a.title = String("a"); b.title = String("b"); }
fun add(n: *mut i64) { n.* += 1; }
