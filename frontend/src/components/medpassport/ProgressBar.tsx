export const ProgressBar = ({ value }: { value: number }) => (
  <div className="fixed top-16 inset-x-0 z-30 h-1 bg-border/40">
    <div
      className="h-full bg-gradient-to-r from-primary via-accent to-primary transition-[width] duration-700 ease-out"
      style={{ width: `${Math.max(0, Math.min(100, value))}%` }}
    />
  </div>
);