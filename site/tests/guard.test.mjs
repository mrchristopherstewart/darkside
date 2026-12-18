import assert from "node:assert/strict";
import { guardWrite, FACTORY_START, FACTORY_LENGTH } from "../js/guard.js";
const bad = (offset, length) => assert.throws(() => guardWrite(offset, length), RangeError);

bad(0x2f000, 0x1000); // below factory
bad(FACTORY_START, FACTORY_LENGTH + 1); // overflow
assert.equal(guardWrite(FACTORY_START, FACTORY_LENGTH), true); // exact fit
bad("0x30000", 4096);
bad(FACTORY_START, -1); // non-integer / negative
bad(FACTORY_START + 1, 4096); // unaligned

console.log("guardWrite: 5 safety cases passed");
