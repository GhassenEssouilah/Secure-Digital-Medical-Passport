import { describe, it, expect, beforeEach } from "vitest";
import { lookupPatient } from "@/lib/patientApi";
import {
  clearStoredSessionToken,
  getStoredSessionToken,
  setStoredSessionToken,
} from "@/lib/bridgeApi";

describe("Frontend session security", () => {
  beforeEach(() => {
    clearStoredSessionToken();
  });

  it("rejects patient lookup when session token is missing", async () => {
    const res = await lookupPatient("");
    expect(res.status).toBe("error");
  });

  it("stores and clears session token in sessionStorage", () => {
    expect(getStoredSessionToken()).toBeNull();
    setStoredSessionToken("sample-token");
    expect(getStoredSessionToken()).toBe("sample-token");
    clearStoredSessionToken();
    expect(getStoredSessionToken()).toBeNull();
  });
});
