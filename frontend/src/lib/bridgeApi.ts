export type HealthResponse = {
  status?: string;
  ok?: boolean;
  otp_ttl_seconds?: number;
  [key: string]: unknown;
};

export type BackendEvent = {
  id?: number;
  time?: string;
  event?: string;
  uid?: string;
  status?: string;
  reason?: string;
  detail?: string;
};

export type EventsResponse = {
  events: BackendEvent[];
};

export type SessionClaimResponse = {
  status: string;
  uid: string;
  token: string;
  expires_at: number;
};

export type SessionVerifyResponse = {
  valid: boolean;
  uid?: string;
  expires_at?: number;
  reason?: string;
};

export type StartFlaskRequest = {
  smtpUser?: string;
  smtpAppPassword?: string;
  smtpFrom?: string;
  scriptPath?: string;
  pythonCmd?: string;
};

export type FlaskLocalStatus = {
  status: "ok" | "error";
  running: boolean;
  pid: number | null;
  startedAt?: string | null;
  scriptPath?: string | null;
  lastError?: string | null;
  lastStdout?: string | null;
  lastStderr?: string | null;
};

const defaultBase = "http://127.0.0.1:5000";
const SESSION_TOKEN_KEY = "medpass_session_token_v1";

export const getStoredSessionToken = (): string | null => {
  try {
    return sessionStorage.getItem(SESSION_TOKEN_KEY);
  } catch {
    return null;
  }
};

export const setStoredSessionToken = (token: string): void => {
  try {
    sessionStorage.setItem(SESSION_TOKEN_KEY, token);
  } catch {
    /* ignore */
  }
};

export const clearStoredSessionToken = (): void => {
  try {
    sessionStorage.removeItem(SESSION_TOKEN_KEY);
  } catch {
    /* ignore */
  }
};

export const getFlaskBaseUrl = (): string => {
  const fromEnv = import.meta.env.VITE_FLASK_BASE_URL as string | undefined;
  return (fromEnv && fromEnv.trim()) || defaultBase;
};

async function requestJson<T>(
  path: string,
  body?: Record<string, unknown>,
  bearerToken?: string,
): Promise<T> {
  const base = getFlaskBaseUrl().replace(/\/$/, "");
  const headers: Record<string, string> = { "Content-Type": "application/json" };
  if (bearerToken) {
    headers.Authorization = `Bearer ${bearerToken}`;
  }
  const res = await fetch(`${base}${path}`, {
    method: body ? "POST" : "GET",
    headers,
    body: body ? JSON.stringify(body) : undefined,
  });

  let parsed: unknown;
  const text = await res.text();
  try {
    parsed = text ? JSON.parse(text) : {};
  } catch {
    parsed = { status: "error", reason: "non_json_response", raw: text };
  }

  if (!res.ok) {
    throw Object.assign(new Error(`HTTP ${res.status}`), {
      statusCode: res.status,
      payload: parsed,
    });
  }

  return parsed as T;
}

async function requestLocalJson<T>(path: string, body?: Record<string, unknown>): Promise<T> {
  const res = await fetch(path, {
    method: body ? "POST" : "GET",
    headers: { "Content-Type": "application/json" },
    body: body ? JSON.stringify(body) : undefined,
  });

  let parsed: unknown;
  const text = await res.text();
  try {
    parsed = text ? JSON.parse(text) : {};
  } catch {
    parsed = { status: "error", reason: "non_json_response", raw: text };
  }

  if (!res.ok) {
    throw Object.assign(new Error(`HTTP ${res.status}`), {
      statusCode: res.status,
      payload: parsed,
    });
  }

  return parsed as T;
}

export const otpBridgeApi = {
  health: () => requestJson<HealthResponse>("/health/otp"),
  events: (limit = 50) =>
    requestJson<EventsResponse>(`/api/events?limit=${Math.max(1, Math.min(200, limit))}`),
  claimSession: (uid: string) => requestJson<SessionClaimResponse>("/api/session/claim", { uid }),
  verifySession: (token: string) =>
    requestJson<SessionVerifyResponse>("/api/session/verify", undefined, token),
  logoutSession: (token: string) =>
    requestJson<{ status: string }>("/api/session/logout", {}, token),
  startFlaskLocal: (payload: StartFlaskRequest) =>
    requestLocalJson<FlaskLocalStatus>("/local-api/start-flask", payload),
  localFlaskStatus: () => requestLocalJson<FlaskLocalStatus>("/local-api/flask-status"),
};
