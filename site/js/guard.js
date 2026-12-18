export const FACTORY_START = 0x30000;
export const FACTORY_LENGTH = 0x1B0000;
const ALIGNMENT = 0x1000;

/** Pure write boundary check: safe to import and test without Web Serial. */
export function guardWrite(offset, length) {
  if (
    !Number.isInteger(offset)
    || !Number.isInteger(length)
    || offset < 0
    || length < 0
  ) {
    throw new RangeError("Offset and length must be non-negative integers.");
  }

  if (offset < FACTORY_START) {
    throw new RangeError("Refusing writes below the factory partition (0x30000).");
  }

  if (offset % ALIGNMENT !== 0) {
    throw new RangeError("Offset must be 4 KB aligned.");
  }

  if (length === 0 || offset + length > FACTORY_START + FACTORY_LENGTH) {
    throw new RangeError("Write exceeds the factory partition.");
  }

  return true;
}
