/// Values that change through a shared pointer: `Cell` and `RefCell`.

extern "C" fun slang_rt_panic(code: RawPtr, message: RawPtr);

/// A value that can be changed through a shared pointer (`*Cell![T]`).
/// It never lends what it holds, so any number of `*Cell` may exist while it
/// changes. `get` copies the value out, if it can be copied; `replace` works for
/// every type. A Cell belongs to one coroutine.
@[cell]
@[coroutines(one)]
pub struct Cell![T] {
    value: T;

    pub fun new(value: T) -> Self {
        return Cell![T].{ value: move value };
    }

    /// Replaces the value; the old one is destroyed.
    @[unsafe]
    pub fun set(self: *Self, value: T) {
        const _old = self.replace(move value);
    }

    /// Puts `value` in place of the value and returns the old one.
    @[unsafe]
    pub fun replace(self: *Self, value: T) -> T {
        const at = self.value.& as RawPtr;
        const old = ptr_read![T](at);
        // Through a `*Cell` nobody knows where the cell is.
        ptr_write![T](at, out_of_regions(move value));
        return old;
    }

    /// Writes `Cell(5)`.
    pub fun fmt(self: *Self, buf: *mut FmtBuf) {
        buf.write_str("Cell(");
        buf.write_part(self.value.&);
        buf.write_str(")");
    }

    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        buf.write_str(f"{type_name![Cell![T]]()}({self.value:r})" as str);
    }
}

/// Returns a copy of the value.
pub fun Cell![T: Copy].get(self: *Self) -> T {
    return self.value;
}

/// A value that can be lent through a shared pointer (`*RefCell![T]`), with
/// the lending checked while the program runs: any number of `borrow()`
/// guards, or one `borrow_mut()` guard, at a time. Breaking that stops the
/// program (RT0013). Suits lists of neighbours in a graph
/// (`RefCell![Vec![*Node]]`). A RefCell belongs to one coroutine.
@[cell]
@[coroutines(one)]
pub struct RefCell![T] {
    value: T;
    /// Readers lent, or -1 while lent to a writer.
    state: Cell![i64];

    pub fun new(value: T) -> Self {
        return RefCell![T].{ value: move value, state: Cell(0) };
    }

    @[unsafe]
    pub fun borrow(self: *Self) -> Ref![T] {
        const s = self.state.get();
        if s < 0 {
            slang_rt_panic(slice_ptr("RT0013"), slice_ptr("RefCell lent for reading while lent for writing"));
        }
        self.state.set(s + 1);
        return Ref![T].{ value: self.value.&, state: self.state.& };
    }

    @[unsafe]
    pub fun borrow_mut(self: *Self) -> RefMut![T] {
        if self.state.get() != 0 {
            slang_rt_panic(slice_ptr("RT0013"), slice_ptr("RefCell lent for writing while already lent"));
        }
        self.state.set(-1);
        return RefMut![T].{ value: self.value.& as RawPtr as *mut T, state: self.state.& };
    }

    /// Writes `RefCell(5)`, or `RefCell(<lent>)` while the value is lent for writing.
    pub fun fmt(self: *Self, buf: *mut FmtBuf) {
        if self.state.get() < 0 {
            buf.write_str("RefCell(<lent>)");
            return;
        }
        buf.write_str("RefCell(");
        buf.write_part(self.value.&);
        buf.write_str(")");
    }

    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        if self.state.get() < 0 {
            buf.write_str(f"{type_name![RefCell![T]]()}(<lent>)" as str);
            return;
        }
        buf.write_str(f"{type_name![RefCell![T]]()}({self.value:r})" as str);
    }
}

/// Reading guard of a RefCell.
pub struct Ref![T] {
    value: *T;
    state: *Cell![i64];

    op deref(self: *Self) -> *T {
        return self.value;
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        self.state.set(self.state.get() - 1);
    }
}

/// Writing guard of a RefCell.
pub struct RefMut![T] {
    value: *mut T;
    state: *Cell![i64];

    op deref(self: *Self) -> *T {
        return self.value as *T;
    }

    op deref_mut(self: *mut Self) -> *mut T {
        return self.value;
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        self.state.set(0);
    }
}
