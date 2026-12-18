// Analytics settings: the ONLY file to edit when the real IDs exist (plus the GoatCounter host in the
// Content-Security-Policy of install.html and update.html). The publish workflow refuses to deploy while
// a placeholder ID is present (see the workflow grep). Set an ID to "" to switch that service off.
window.DARKSIDE_ANALYTICS = {
  // Google Analytics 4 measurement ID (loaded only after the visitor clicks Accept).
  gaMeasurementId: "G-ZPG3L0KNWV",
  // GoatCounter site code: counts go to https://<code>.goatcounter.com/count (cookieless, no consent needed).
  goatCounterCode: "darkside",
};
