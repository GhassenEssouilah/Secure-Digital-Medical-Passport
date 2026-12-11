import { defineConfig, type Plugin } from "vite";
import react from "@vitejs/plugin-react-swc";
import path from "path";
import type { IncomingMessage, ServerResponse } from "node:http";
import { spawn, type ChildProcessWithoutNullStreams } from "node:child_process";
import { componentTagger } from "lovable-tagger";

function makeLocalFlaskBridgePlugin(): Plugin {
  let flaskProc: ChildProcessWithoutNullStreams | null = null;
  let lastStdout: string | null = null;
  let lastStderr: string | null = null;
  let lastError: string | null = null;
  let startedAt: string | null = null;
  let runningScriptPath: string | null = null;

  const defaultScriptPath = path.resolve(__dirname, "../backend/app.py");
  const defaultSmtpUser = process.env.SMTP_USER ?? "";
  const defaultSmtpPass = process.env.SMTP_APP_PASSWORD ?? "";
  const defaultSmtpFrom = process.env.SMTP_FROM ?? defaultSmtpUser;
  const defaultOtpReceiver = process.env.OTP_RECEIVER ?? defaultSmtpUser;
  const defaultAesKey = process.env.AES_KEY ?? "";
  const defaultOtpTtlSeconds = process.env.OTP_TTL_SECONDS ?? "180";
  const defaultPythonCmd = process.env.PYTHON_CMD ?? "py";

  const writeJson = (res: ServerResponse, statusCode: number, payload: unknown) => {
    res.statusCode = statusCode;
    res.setHeader("Content-Type", "application/json; charset=utf-8");
    res.end(JSON.stringify(payload));
  };

  const readJson = async (req: IncomingMessage): Promise<Record<string, unknown>> => {
    const chunks: Buffer[] = [];
    for await (const chunk of req) {
      chunks.push(Buffer.isBuffer(chunk) ? chunk : Buffer.from(chunk));
    }
    if (chunks.length === 0) {
      return {};
    }
    const raw = Buffer.concat(chunks).toString("utf-8").trim();
    if (!raw) {
      return {};
    }
    return JSON.parse(raw);
  };

  const isRunning = () => !!flaskProc && flaskProc.exitCode === null && !flaskProc.killed;

  return {
    name: "local-flask-bridge",
    configureServer(server) {
      server.middlewares.use(async (req, res, next) => {
        const url = req.url ?? "";

        if (req.method === "GET" && url.startsWith("/local-api/flask-status")) {
          writeJson(res, 200, {
            status: "ok",
            running: isRunning(),
            pid: flaskProc?.pid ?? null,
            startedAt,
            scriptPath: runningScriptPath,
            lastError,
            lastStdout,
            lastStderr,
          });
          return;
        }

        if (req.method === "POST" && url.startsWith("/local-api/start-flask")) {
          try {
            if (isRunning()) {
              writeJson(res, 200, {
                status: "ok",
                running: true,
                pid: flaskProc?.pid ?? null,
                startedAt,
                scriptPath: runningScriptPath,
                lastError,
                lastStdout,
                lastStderr,
              });
              return;
            }

            const body = await readJson(req);
            const scriptPath = String(body.scriptPath ?? defaultScriptPath).trim();
            const smtpUser = String(body.smtpUser ?? defaultSmtpUser).trim();
            const smtpAppPassword = String(body.smtpAppPassword ?? defaultSmtpPass).trim();
            const smtpFrom = String(body.smtpFrom ?? defaultSmtpFrom).trim();
            const otpReceiver = String(body.otpReceiver ?? defaultOtpReceiver).trim();
            const aesKey = String(body.aesKey ?? defaultAesKey).trim();
            const otpTtlSeconds = String(body.otpTtlSeconds ?? defaultOtpTtlSeconds).trim();
            const pythonCmd = String(body.pythonCmd ?? defaultPythonCmd).trim();

            const env = {
              ...process.env,
              SMTP_USER: smtpUser,
              SMTP_APP_PASSWORD: smtpAppPassword,
              SMTP_FROM: smtpFrom,
              OTP_RECEIVER: otpReceiver,
              AES_KEY: aesKey,
              OTP_TTL_SECONDS: otpTtlSeconds,
            };

            const cwd = path.dirname(scriptPath);
            const args = [scriptPath];

            flaskProc = spawn(pythonCmd, args, {
              cwd,
              env,
              shell: false,
              windowsHide: true,
              stdio: ["ignore", "pipe", "pipe"],
            });

            startedAt = new Date().toISOString();
            runningScriptPath = scriptPath;
            lastError = null;

            flaskProc.stdout.on("data", (data: Buffer) => {
              lastStdout = data.toString("utf-8").trim();
            });

            flaskProc.stderr.on("data", (data: Buffer) => {
              lastStderr = data.toString("utf-8").trim();
            });

            flaskProc.on("error", (err: Error) => {
              lastError = err.message;
            });

            flaskProc.on("close", () => {
              flaskProc = null;
            });

            writeJson(res, 200, {
              status: "ok",
              running: true,
              pid: flaskProc.pid ?? null,
              startedAt,
              scriptPath: runningScriptPath,
              lastError,
              lastStdout,
              lastStderr,
            });
            return;
          } catch (err: unknown) {
            const reason = err instanceof Error ? err.message : "failed to start flask";
            writeJson(res, 500, {
              status: "error",
              running: false,
              reason,
              lastError,
              lastStdout,
              lastStderr,
            });
            return;
          }
        }

        next();
      });
    },
  };
}

// https://vitejs.dev/config/
export default defineConfig(({ mode }) => ({
  server: {
    host: "::",
    port: 8080,
    hmr: {
      overlay: false,
    },
  },
  plugins: [
    react(),
    makeLocalFlaskBridgePlugin(),
    mode === "development" && componentTagger(),
  ].filter(Boolean),
  resolve: {
    alias: {
      "@": path.resolve(__dirname, "./src"),
    },
    dedupe: [
      "react",
      "react-dom",
      "react/jsx-runtime",
      "react/jsx-dev-runtime",
      "@tanstack/react-query",
      "@tanstack/query-core",
    ],
  },
}));
