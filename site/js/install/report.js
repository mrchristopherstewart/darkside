// Timestamped log and the "Send report" link. Before the log goes into the URL, redact() masks MAC
// addresses (with colons, with dashes, or as 12 bare hex digits), backup file names, and local file
// paths (Windows drive paths and /Users or /home paths, including ones with spaces). It cannot
// recognise every personal detail, which is why the user sees the issue text on GitHub before
// submitting it.

export const REPORT_REPO = "mrchristopherstewart/darkside";
/** Browsers and GitHub cope with URLs of about this length; longer reports point to Copy log. */
export const MAX_URL = 7000;

/** Mask MAC addresses (with or without separators) and anything that looks like a local path. */
export function redact(text) {
  return String(text)
    .replace(/\b[0-9a-f]{2}([:-])(?:[0-9a-f]{2}\1){4}[0-9a-f]{2}\b/gi, "xx:xx:xx:xx:xx:xx")
    .replace(/darkside-backup-[0-9a-f]{12}/gi, "darkside-backup-xxxxxxxxxxxx")
    .replace(/\b[0-9a-f]{12}\b/gi, "xxxxxxxxxxxx")
    // A path runs to the end of the line or a quote, so folder names with spaces are masked too.
    .replace(/\b[A-Za-z]:[\\/][^\n"'<>|]*/g, "<path>")
    .replace(/(^|[\s"'(=])\/(?:Users|home)\/[^\n"'<>|]*/g, "$1<path>");
}

function buildUrl(log, env, cut) {
  const body = [
    "**What happened?**", "", "<!-- Describe what you saw on the puck and on the page. -->", "",
    `**Page:** ${env.page ?? "install"}`,
    `**Browser:** ${redact(env.userAgent ?? "")}`, "",
    "**Log** (addresses and paths masked)",
    ...(cut ? ["The log was too long for this link, so its first lines are cut. On the page, click Copy log and paste the full log here instead."] : []),
    "```", log, "```",
  ].join("\n");
  const q = new URLSearchParams({ title: "Installer report", labels: "installer", body });
  return `https://github.com/${REPORT_REPO}/issues/new?${q.toString()}`;
}

/**
 * A prefilled GitHub "new issue" URL with the (redacted) log, at most MAX_URL characters: when the
 * log does not fit, its oldest lines are cut and the text says to use Copy log.
 * @param {string} logText
 * @param {{userAgent?: string, page?: string}} [env]
 * @returns {string}
 */
export function reportUrl(logText, env = {}) {
  const full = redact(logText);
  let url = buildUrl(full, env, false);
  let keep = full.length;
  while (url.length > MAX_URL && keep > 0) {
    // Encoding can triple a character, so cut by the overflow and try again.
    keep = Math.max(0, keep - Math.max(64, Math.ceil((url.length - MAX_URL) / 2)));
    url = buildUrl(`[... earlier lines cut ...]\n${full.slice(full.length - keep)}`, env, true);
  }
  return url;
}

/** A log that keeps every line with a local timestamp. */
export function createLog(onChange = () => {}, clock = () => new Date()) {
  const lines = [];
  return {
    add(message) {
      const t = clock();
      const stamp = `${t.toTimeString().slice(0, 8)}.${String(t.getMilliseconds()).padStart(3, "0")}`;
      for (const part of String(message).split("\n")) lines.push(`[${stamp}] ${part}`);
      onChange(lines);
    },
    text: () => lines.join("\n"),
    lines: () => [...lines],
  };
}
