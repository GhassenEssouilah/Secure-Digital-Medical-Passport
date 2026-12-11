import { useEffect, useState } from "react";

export const CountdownTimer = ({
  seconds,
  onExpire,
  resetKey,
}: {
  seconds: number;
  onExpire: () => void;
  resetKey: number;
}) => {
  const [left, setLeft] = useState(seconds);

  useEffect(() => {
    setLeft(seconds);
  }, [resetKey, seconds]);

  useEffect(() => {
    if (left <= 0) {
      onExpire();
      return;
    }
    const t = setTimeout(() => setLeft((l) => l - 1), 1000);
    return () => clearTimeout(t);
  }, [left, onExpire]);

  const m = Math.floor(left / 60);
  const s = (left % 60).toString().padStart(2, "0");
  return <span className="font-mono">{`${m}:${s}`}</span>;
};
