#ifdef GL_ES
precision mediump float;
#endif

uniform mat3  outputToWorld;

uniform vec4  color;
uniform int   blades;
uniform float intensity;
uniform float angle;
uniform float bias;
uniform float sharpness;

// never watch into the sun ;)

void main( void )
{
  vec2 p = .03 * (outputToWorld * vec3(gl_FragCoord.xy, 1.0)).xy;

  float a = atan(p.y, p.x) - radians(angle);

  // pow() is undefined for a negative base: the dark side of each blade
  // gave 0 on some drivers and NaN on others.
  float b = max(sin(a * float(blades)) + .01 * bias, 0.0);
	float blade  = intensity * clamp(pow(b, sharpness), 0.0, 1.0);

  // The sun's center pixel would divide by 0 (NaN with a transparent color).
  gl_FragColor = vec4(color.rgb * color.a, color.a);            // Premultiplication
  gl_FragColor = gl_FragColor * (1.0 + blade) / max(length(p), 1e-4);
}

