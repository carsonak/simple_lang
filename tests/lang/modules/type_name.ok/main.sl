//@ rule: module.type_name

import shapes;
import shapes.area;

fun main() { println(shapes.measure() + area.calc()); }
