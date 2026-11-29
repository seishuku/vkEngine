#version 450

layout(location=0) in vec2 UV;

layout(binding=0) uniform sampler2D Image;

layout(push_constant) uniform PC
{
	int stepX, stepY;
	uint downsample, padding;
};

layout(location=0) out vec4 Output;

void main(void)
{
	ivec2 pixel=ivec2(gl_FragCoord.xy);

	if(downsample!=0)
	{
		ivec2 sourceSize=textureSize(Image, 0);
		ivec2 sourcePixel=pixel*2;
		Output=vec4(0.0);
		float count=0.0;

		for(int y=0;y<2;y++)
		{
			for(int x=0;x<2;x++)
			{
				ivec2 p=sourcePixel+ivec2(x, y);

				if(all(lessThan(p, sourceSize)))
				{
					Output+=texelFetch(Image, p, 0);
					count+=1.0;
				}
			}
		}

		Output/=count;
		return;
	}

	Output=texelFetch(Image, pixel, 0);
	ivec2 previousPixel=pixel-ivec2(stepX, stepY);

	if(all(greaterThanEqual(previousPixel, ivec2(0))))
		Output+=texelFetch(Image, previousPixel, 0);
}
