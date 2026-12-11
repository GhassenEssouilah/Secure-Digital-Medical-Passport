import { useEffect, useState } from "react";

export const CircularCountdown = ({
  seconds,
  resetKey,
  onExpire,
  size = 80,
}: {
  seconds: number;
  resetKey: number;
  onExpire: () => void;
  size?: number;
}) => {
  const [left, setLeft] = useState(seconds);

  useEffect(() => setLeft(seconds), [resetKey, seconds]);

  useEffect(() => {
    if (left <= 0) {
      onExpire();
      return;
    }
    const t = setTimeout(() => setLeft((l) => l - 1), 1000);
    return () => clearTimeout(t);
  }, [left, onExpire]);

  const radius = (size - 8) / 2;
  const circumference = 2 * Math.PI * radius;
  const progress = left / seconds;
  const offset = circumference * (1 - progress);

  const m = Math.floor(left / 60);
  const s = (left % 60).toString().padStart(2, "0");

  return (
    <div className="relative inline-flex items-center justify-center" style={{ width: size, height: size }}>
      <svg className="absolute inset-0 -rotate-90" width={size} height={size}>
        <circle
          cx={size / 2}
          cy={size / 2}
          r={radius}
          stroke="hsl(var(--border))"
          strokeWidth="4"
          fill="none"
        />
        <circle
          cx={size / 2}
          cy={size / 2}
          r={radius}
          stroke={left < 20 ? "hsl(var(--destructive))" : "hsl(var(--accent))"}
          strokeWidth="4"
          fill="none"
          strokeLinecap="round"
          strokeDasharray={circumference}
          strokeDashoffset={offset}
          style={{ transition: "stroke-dashoffset 1s linear, stroke 0.3s" }}
        />
      </svg>
      <span className="font-mono text-sm font-bold text-foreground">{`${m}:${s}`}</span>
    </div>
  );
};