import { cn } from "@/lib/utils";

export const SonarRings = ({ className }: { className?: string }) => (
  <div className={cn("absolute inset-0 flex items-center justify-center pointer-events-none", className)}>
    <span className="absolute h-32 w-32 rounded-full border-2 border-accent/40 animate-sonar-1" />
    <span className="absolute h-32 w-32 rounded-full border-2 border-accent/40 animate-sonar-2" />
    <span className="absolute h-32 w-32 rounded-full border-2 border-accent/40 animate-sonar-3" />
  </div>
);
