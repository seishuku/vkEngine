#version 450

layout(location=0) in vec2 UV;

layout(binding=0) uniform sampler2D Image;

layout(location=0) out vec4 Output;

layout(push_constant) uniform pc
{
	vec2 direction;
};

void main(void)
{
	const float weights[]={ 0.161833, 0.128974, 0.085719, 0.047509, 0.021959, 0.008464, 0.002719 };
	const float offsets[]={ 1.482788, 3.459907, 5.437196, 7.414743, 9.392641, 11.370983, 13.349760 };

	vec2 size=(1.0/textureSize(Image, 0))*direction;

	Output=texture(Image, UV)*0.085646;

	for(int i=0;i<7;i++)
	{
		vec2 offset=size*offsets[i];

		Output+=texture(Image, UV+offset)*weights[i];
		Output+=texture(Image, UV-offset)*weights[i];
	}
}
